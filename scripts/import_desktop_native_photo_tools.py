"""Reproduce pinned Telegram photo brush animations without runtime rlottie."""
from __future__ import annotations
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'client/src/app_desktop/assets/native'
TD = '690d9209eebef6b2d4efc1778b2a100b9fa6d55f'
RL = '8c69fc20cf2e150db304311f1233a4b55a8892d7'

def digest(data):
    return hashlib.sha256(data).hexdigest()

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', required=True, type=Path)
    parser.add_argument('--renderer', required=True, type=Path)
    parser.add_argument('--renderer-source', required=True, type=Path)
    parser.add_argument('--renderer-repo', required=True, type=Path)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    for repo, commit in ((args.reference_root, TD), (args.renderer_repo, RL)):
        assert subprocess.check_output(['git', '-C', str(repo), 'rev-parse', 'HEAD'], text=True).strip() == commit
    assert subprocess.run(['git', '-C', str(args.renderer_repo), 'diff', '--quiet', 'HEAD']).returncode == 0
    tool_source = desktop_asset_path(TARGET, 'photo-editor/tools/export.cpp')
    recipe = desktop_asset_path(TARGET, 'photo-editor/tools/CMakeLists.txt')
    assert args.renderer_source.read_bytes() == tool_source.read_bytes()
    manifest = json.loads((desktop_asset_path(TARGET, 'manifest.json')).read_text(encoding='utf-8'))
    for item in manifest['assets'] + manifest['support_files']:
        assert digest((desktop_asset_path(TARGET, item['path'])).read_bytes()) == item['sha256'], item['path']
    prepared, records = {}, []
    provenance = dict(schema='native-photo-tool-atlases/v1', tdesktop_commit=TD,
                      rlottie_commit=RL, renderer_source_sha256=digest(tool_source.read_bytes()),
                      build_recipe_sha256=digest(recipe.read_bytes()), logical_canvas=[20, 20],
                      frame_start=0, frame_end=29, hover_duration_ms=350, sources=[])
    env = os.environ.copy()
    env['PATH'] = 'C:/Qt/6.11.0/msvc2022_64/bin' + os.pathsep + env.get('PATH', '')
    with tempfile.TemporaryDirectory(prefix='native-photo-tools-') as temporary:
        directory = Path(temporary)
        for name in ('pen', 'arrow', 'marker', 'blur', 'eraser'):
            source = f'Telegram/Resources/animations/photo_editor/{name}.tgs'
            data = subprocess.check_output(['git', '-C', str(args.reference_root), 'show', TD + ':' + source])
            raw = gzip.decompress(data)
            document = json.loads(raw)
            assert (document['w'], document['h'], document['fr'], document.get('ip', 0), document['op']) == (240, 240, 60, 0, 30)
            path = f'photo-editor/{name}.tgs'
            prepared[path] = data
            common = dict(source=source, source_sha256=digest(data), required=True,
                          source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',
                          source_evidence=f'editor/color_picker.cpp ToolLottieButton; rlottie {RL}')
            records.append(dict(common, path=path, sha256=digest(data), bytes=len(data),
                                id=f'A-native-photo-tool-{name}-tgs', type='animation', status='reused',
                                handling_decision='Original compressed animation bytes unchanged.',
                                implementation_target='client/src/app_desktop/assets/native/' + path))
            (directory / (name + '.json')).write_bytes(raw)
            result = subprocess.run([str(args.renderer.resolve()), str(directory / (name + '.json')),
                                     str(directory), name], env=env, check=True, capture_output=True, text=True, timeout=60)
            entry = dict(source=source, source_sha256=digest(data), json_sha256=digest(raw),
                         renderer_result=result.stdout.strip(), atlases=[])
            for scale in (1, 2, 3):
                output = directory / f'{name}@{scale}x.png'
                image = Image.open(output).convert('RGBA')
                assert image.size == (20 * 30 * scale, 20 * scale)
                assert image.getchannel('A').getextrema()[1] > 0
                data = output.read_bytes()
                path = f'photo-editor/{name}@{scale}x.png'
                prepared[path] = data
                rgba = digest(image.tobytes())
                frames = [digest(image.crop((i * 20 * scale, 0, (i + 1) * 20 * scale, 20 * scale)).tobytes()) for i in range(30)]
                entry['atlases'].append(dict(path=path, scale=scale, pixel_size=list(image.size), rgba_sha256=rgba, frame_rgba_sha256=frames))
                records.append(dict(common, path=path, sha256=digest(data), bytes=len(data),
                                    id=f'A-native-photo-tool-{name}-{scale}x', type='image', status='derived',
                                    pixel_size=list(image.size), scale=scale, rgba_sha256=rgba,
                                    handling_decision='All30 original frames at source20px logical size; original RGBA, no tint or redraw.',
                                    implementation_target='client/src/app_desktop/assets/native/' + path))
            provenance['sources'].append(entry)
    prepared['photo-editor/provenance.json'] = (json.dumps(provenance, indent=2) + '\n').encode()
    old = [item for item in manifest['assets'] if not item['path'].startswith('photo-editor/')]
    index = next(i for i, item in enumerate(old) if item['path'].startswith('icons/photo_editor/'))
    manifest['assets'] = old[:index] + records + old[index:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({item['path'] for item in manifest['assets']}) == manifest['asset_count'] == 788
    notice = (desktop_asset_path(TARGET, 'NOTICE.md')).read_text(encoding='utf-8')
    if '## Photo drawing tool animations' not in notice:
        notice += ('\n## Photo drawing tool animations\n\n'
                   f'Five original photo_editor TGS resources from Telegram Desktop {TD} are preserved unchanged.\n'
                   f'All30 frames are rendered with desktop-app/rlottie {RL}, at native20px and1x/2x/3x.\n'
                   'Original RGBA artwork is preserved. No artwork is redrawn. Source licensing remains unchanged.\n'
                   'The LGPL-2.1-or-later renderer is obtained separately and used only at build time.\n'
                   'Copy tools/desktop_assets/native_photo_editor to a temporary directory, configure RLOTTIE_SOURCE_DIR to the pinned\n'
                   'clean source and CMAKE_PREFIX_PATH to Qt6, and build native_photo_frames.\n'
                   'Run scripts/import_desktop_native_photo_tools.py; provenance includes every frame RGBA hash.\n')
    prepared['NOTICE.md'] = notice.encode()
    support = {item['path']: item for item in manifest['support_files']}
    for path in ('NOTICE.md', 'photo-editor/provenance.json', 'photo-editor/tools/export.cpp', 'photo-editor/tools/CMakeLists.txt'):
        support[path] = dict(path=path, sha256=digest(prepared[path] if path in prepared else (desktop_asset_path(TARGET, path)).read_bytes()))
    manifest['support_files'] = list(support.values())
    assert len(support) == 22
    prepared['manifest.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    for path, data in prepared.items():
        destination = desktop_asset_path(TARGET, path)
        if args.verify_only:
            assert destination.read_bytes() == data, path
        else:
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
    print(('Verified' if args.verify_only else 'Imported') + '788 assets/22support;5original TGS,15full30-frame atlases')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
