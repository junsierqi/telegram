"""Copy original pinned lib_ui checkbox masks without raster conversion."""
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
UI = '2485c73fa0d5bd387a218461467d048ba7203f6a'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--lib-ui-root', required=True, type=Path)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    manifest = json.loads((desktop_asset_path(TARGET, 'manifest.json')).read_text(encoding='utf-8'))
    assert manifest['lib_ui_commit'] == UI
    for entry in manifest['assets'] + manifest['support_files']:
        assert digest((desktop_asset_path(TARGET, entry['path'])).read_bytes()) == entry['sha256'], entry['path']
    prepared, records = {}, []
    for scale in (1, 2, 3):
        suffix = '' if scale == 1 else f'@{scale}x'
        source = f'icons/default_checkbox_check{suffix}.png'
        data = subprocess.check_output(['git', '-C', str(args.lib_ui_root), 'show', UI + ':' + source])
        image = Image.open(io.BytesIO(data))
        assert image.size == (14 * scale, 10 * scale)
        path = f'icons/controls/default_checkbox_check{suffix}.png'
        prepared[path] = data
        records.append(dict(path=path, sha256=digest(data), bytes=len(data),
                            source=source, source_commit=UI,
                            source_url=f'https://raw.githubusercontent.com/desktop-app/lib_ui/{UI}/{source}',
                            pixel_size=list(image.size), scale=scale,
                            rgba_sha256=digest(image.convert('RGBA').tobytes()),
                            logical_offset=[4, 7], logical_canvas=[22, 22],
                            id=f'A-native-checkbox-check-{scale}x', type='icon-mask', required=True,
                            license='GPL-3.0-or-later; see NOTICE.md and LICENSE-GPL-3.0.txt',
                            source_evidence=f'lib_ui {UI} ui/widgets/widgets.style defaultCheckboxIcon; checkbox.cpp CheckView::paint',
                            status='reused', handling_decision='Original PNG bytes; source14x10 mask at4,7 on22px checkbox canvas.',
                            implementation_target='client/src/app_desktop/assets/native/' + path))
    for scale in (1, 2, 3):
        suffix = '' if scale == 1 else f'@{scale}x'
        source = f'icons/box_button_back{suffix}.png'
        data = subprocess.check_output(['git', '-C', str(args.lib_ui_root), 'show', UI + ':' + source])
        image = Image.open(io.BytesIO(data))
        assert image.size == (16 * scale, 16 * scale)
        path = source
        prepared[path] = data
        records.append(dict(path=path, sha256=digest(data), bytes=len(data), source=source, source_commit=UI,
                            source_url=f'https://raw.githubusercontent.com/desktop-app/lib_ui/{UI}/{source}',
                            pixel_size=list(image.size), scale=scale, rgba_sha256=digest(image.convert('RGBA').tobytes()),
                            logical_offset=[20, 20], logical_canvas=[56, 56], id=f'A-native-intro-back-{scale}x',
                            type='icon-mask', required=True, license='GPL-3.0-or-later; see NOTICE.md and LICENSE-GPL-3.0.txt',
                            source_evidence=f'lib_ui {UI} widgets.style backButtonIcon; intro.style introBackButton56/ripple40',
                            status='reused', handling_decision='Original16px mask bytes centered in native56px intro back button; no resampling.',
                            implementation_target='client/src/app_desktop/assets/native/' + path))
    for scale in (1, 2, 3):
        suffix = '' if scale == 1 else f'@{scale}x'
        source = f'icons/simple_close{suffix}.png'
        data = subprocess.check_output(['git', '-C', str(args.lib_ui_root), 'show', UI + ':' + source])
        image = Image.open(io.BytesIO(data))
        assert image.size == (10 * scale, 10 * scale)
        prepared[source] = data
        records.append(dict(path=source, sha256=digest(data), bytes=len(data), source=source, source_commit=UI,
                            source_url=f'https://raw.githubusercontent.com/desktop-app/lib_ui/{UI}/{source}',
                            pixel_size=list(image.size), scale=scale, rgba_sha256=digest(image.convert('RGBA').tobytes()),
                            id=f'A-native-simple-close-{scale}x', type='icon-mask', required=True,
                            license='GPL-3.0-or-later; see NOTICE.md and LICENSE-GPL-3.0.txt',
                            source_evidence=f'lib_ui {UI} basic.style smallCloseIcon; window.style notifyClose',
                            status='reused', handling_decision='Original10px mask bytes; no resampling.',
                            implementation_target='client/src/app_desktop/assets/native/' + source))
    for scale in (1, 2, 3):
        suffix = '' if scale == 1 else f'@{scale}x'
        source = f'icons/fade_horizontal{suffix}.png'
        data = subprocess.check_output(['git', '-C', str(args.lib_ui_root), 'show', UI + ':' + source])
        image = Image.open(io.BytesIO(data))
        assert image.size == (40 * scale, scale)
        prepared[source] = data
        records.append(dict(path=source, sha256=digest(data), bytes=len(data), source=source, source_commit=UI,
                            source_url=f'https://raw.githubusercontent.com/desktop-app/lib_ui/{UI}/{source}',
                            pixel_size=list(image.size), scale=scale, rgba_sha256=digest(image.convert('RGBA').tobytes()),
                            id=f'A-native-notification-fade-{scale}x', type='icon-mask', required=True,
                            license='GPL-3.0-or-later; see NOTICE.md and LICENSE-GPL-3.0.txt',
                            source_evidence=f'lib_ui {UI} fade_horizontal; window.style notifyFadeRight',
                            status='reused', handling_decision='Original40x1 mask bytes; stretch vertically as source Icon::fill.',
                            implementation_target='client/src/app_desktop/assets/native/' + source))
    original = [entry for entry in manifest['assets'] if entry['path'] not in prepared]
    index = next(i for i, entry in enumerate(original) if entry['path'].startswith('photo-editor/'))
    manifest['assets'] = original[:index] + records + original[index:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({entry['path'] for entry in manifest['assets']}) == manifest['asset_count'] == 788
    icons = json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text(encoding='utf-8'))
    icons['checkbox_check'] = 'controls/default_checkbox_check'
    icons['intro_back'] = 'box_button_back'
    icons['notification_close'] = 'simple_close'
    icons['notification_fade'] = 'fade_horizontal'
    prepared['icon-map.json'] = (json.dumps(icons, indent=2) + '\n').encode()
    notice = (desktop_asset_path(TARGET, 'NOTICE.md')).read_text(encoding='utf-8')
    if '## Checkbox control masks' not in notice:
        notice += (f'\n## Checkbox control masks\n\nOriginal lib_ui {UI} default_checkbox_check PNGs at1x/2x/3x\n'
                   'are copied byte-for-byte. widgets.style places the14x10 mask at4,7 on22px canvas.\n'
                   'Run scripts/import_desktop_native_check_controls.py with a clone containing the pinned commit.\n'
                   'No renderer, tracing or image resampling is involved. Upstream GPL-3.0-or-later licensing is unchanged.\n')
    if '## Intro back masks' not in notice:
        notice += (f'\n## Intro back masks\n\nOriginal lib_ui {UI} box_button_back PNGs at1x/2x/3x are copied byte-for-byte.\n'
                   'introBackButton uses the16px mask centered in a56px control with a40px ripple area.\n')
    if '## Small close masks' not in notice:
        notice += f'\n## Small close masks\n\nOriginal lib_ui {UI} simple_close PNGs at1x/2x/3x retain their10px canvas and original bytes. Used by the native notification sample close glyph.\n'
    if '## Notification action fade' not in notice:
        notice += f'\n## Notification action fade\n\nOriginal lib_ui {UI} fade_horizontal PNGs retain their40x1 canvas at1x/2x/3x and original bytes. Used by window.style notifyFadeRight with the existing mask decoder and vertical fill.\n'
    prepared['NOTICE.md'] = notice.encode()
    for entry in manifest['support_files']:
        if entry['path'] in prepared:
            entry['sha256'] = digest(prepared[entry['path']])
    prepared['manifest.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    for path, data in prepared.items():
        destination = desktop_asset_path(TARGET, path)
        if args.verify_only:
            assert destination.read_bytes() == data, path
        else:
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
    print(('Verified' if args.verify_only else 'Imported') + '788 assets/22support;12original lib_ui checkbox/intro/close/fade masks')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
