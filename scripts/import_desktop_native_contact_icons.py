"""Render pinned contact-action TGS frames with the original pinned rlottie."""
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
    target = TARGET.resolve()
    assert target.is_relative_to(ROOT.resolve())
    manifest = json.loads((desktop_asset_path(target, 'manifest.json')).read_text(encoding='utf-8'))
    for entry in manifest['assets'] + manifest['support_files']:
        assert digest((desktop_asset_path(target, entry['path'])).read_bytes()) == entry['sha256'], entry['path']
    for repo, commit in ((args.reference_root, TD), (args.renderer_repo, RL)):
        assert subprocess.check_output(['git', '-C', str(repo), 'rev-parse', 'HEAD'], text=True).strip() == commit
    assert subprocess.run(['git', '-C', str(args.renderer_repo), 'diff', '--quiet', 'HEAD']).returncode == 0
    assert args.renderer_source.read_bytes() == (desktop_asset_path(target, 'contact/tools/export.cpp')).read_bytes()
    prepared = {}
    records = []
    provenance = {'schema': 'native-contact-action-atlases/v1', 'tdesktop_commit': TD,
                  'rlottie_commit': RL, 'renderer_source_sha256': digest(args.renderer_source.read_bytes()),
                  'build_recipe_sha256': digest((desktop_asset_path(target, 'contact/tools/CMakeLists.txt')).read_bytes()),
                  'logical_canvas': [44, 44], 'frame_start': 0, 'frame_end': 21,
                  'source_geometry': 'restoreUserpicIcon.size22*2; settingsButtonLight.iconLeft20-44/4=9',
                  'sources': []}
    env = os.environ.copy()
    qt = Path('C:/Qt/6.11.0/msvc2022_64/bin')
    if qt.is_dir():
        env['PATH'] = str(qt) + os.pathsep + env.get('PATH', '')
    with tempfile.TemporaryDirectory(prefix='native-contact-icons-') as temporary:
        directory = Path(temporary).resolve()
        assert directory.parent == Path(tempfile.gettempdir()).resolve()
        for name in ('photo_suggest_icon', 'camera_outline'):
            source = f'Telegram/Resources/animations/{name}.tgs'
            content = subprocess.check_output(['git', '-C', str(args.reference_root), 'show', TD + ':' + source])
            raw = gzip.decompress(content)
            document = json.loads(raw)
            assert document['fr'] == 60 and document['op'] - document.get('ip', 0) >= 22
            path = f'contact/{name}.tgs'
            prepared[path] = content
            records.append({'path': path, 'sha256': digest(content), 'bytes': len(content),
                            'source': source, 'id': 'A-native-contact-' + name + '-tgs', 'type': 'animation',
                            'required': True, 'source_evidence': f'Telegram Desktop {TD} {source}',
                            'handling_decision': 'Preserve original compressed animation bytes; render only source custom frames0..21.',
                            'status': 'reused', 'implementation_target': (desktop_asset_path(TARGET, path)).relative_to(ROOT).as_posix()})
            (directory / (name + '.json')).write_bytes(raw)
            result = subprocess.run([str(args.renderer.resolve()), str(directory / (name + '.json')),
                                     str(directory), name], env=env, check=True, capture_output=True, text=True, timeout=60)
            entry = {'source': source, 'source_sha256': digest(content), 'json_sha256': digest(raw),
                     'source_total_frames': document['op'] - document.get('ip', 0), 'frame_rate': 60,
                     'renderer_result': result.stdout.strip(), 'atlases': []}
            for scale in (1, 2, 3):
                output = directory / f'{name}@{scale}x.png'
                image = Image.open(output).convert('RGBA')
                assert image.size == (44 * 22 * scale, 44 * scale)
                assert image.getchannel('A').getextrema()[1] > 0
                path = f'contact/{name}@{scale}x.png'
                data = output.read_bytes()
                prepared[path] = data
                rgba = digest(image.tobytes())
                entry['atlases'].append({'path': path, 'scale': scale, 'pixel_size': list(image.size), 'rgba_sha256': rgba})
                records.append({'path': path, 'sha256': digest(data), 'bytes': len(data),
                                'pixel_size': list(image.size), 'scale': scale, 'source': source,
                                'id': f'A-native-contact-{name}-{scale}x', 'type': 'image', 'required': True,
                                'source_evidence': f'Telegram Desktop {TD} {source}; original rlottie {RL}',
                                'handling_decision': 'Original renderer frames0..21 on unchanged44px canvas; no redraw or resampling.',
                                'status': 'derived', 'rgba_sha256': rgba,
                                'implementation_target': (desktop_asset_path(TARGET, path)).relative_to(ROOT).as_posix()})
            provenance['sources'].append(entry)
    prepared['contact/provenance.json'] = (json.dumps(provenance, indent=2) + '\n').encode()
    original = [entry for entry in manifest['assets'] if not entry['path'].startswith('contact/')]
    index = next(i for i, entry in enumerate(original) if entry['path'].startswith(('emoji/', 'icons/emoji/')))
    manifest['assets'] = original[:index] + records + original[index:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({entry['path'] for entry in manifest['assets']}) == manifest['asset_count'] == 788
    notice = (desktop_asset_path(target, 'NOTICE.md')).read_text(encoding='utf-8')
    if '## Contact action animation atlases' not in notice:
        notice += ('\n## Contact action animation atlases\n\n'
                   'Original photo_suggest_icon.tgs and camera_outline.tgs are preserved byte-for-byte.\n'
                   'Frames0..21 are rendered at original44px logical canvas and1x/2x/3x using the exact\n'
                   f'Telegram-pinned desktop-app/rlottie {RL}. The build-only renderer is not shipped.\n'
                   'The six PNG atlases preserve original artwork and alpha; no AI artwork or substitute icons are used.\n'
                   'Original Telegram resource authorship/licensing remains unchanged. Renderer source is LGPL-2.1-or-later;\n'
                   'it is obtained separately for reproducibility. Copy tools/desktop_assets/native_contact into a temporary root, clone the pinned\n'
                   'renderer as its source subdirectory, configure with installed Qt6, and build native_contact_frames.\n'
                   'Import with scripts/import_desktop_native_contact_icons.py; provenance records source/recipe/RGBA hashes.\n')
    prepared['NOTICE.md'] = notice.encode()
    support = {entry['path']: entry for entry in manifest['support_files']}
    for path in ('NOTICE.md', 'contact/provenance.json', 'contact/tools/export.cpp', 'contact/tools/CMakeLists.txt'):
        support[path] = {'path': path, 'sha256': digest(prepared.get(path, (desktop_asset_path(target, path)).read_bytes() if (desktop_asset_path(target, path)).is_file() else b''))}
    manifest['support_files'] = list(support.values())
    if args.verify_only:
        for path, data in prepared.items():
            assert (desktop_asset_path(target, path)).read_bytes() == data, path
        assert (desktop_asset_path(target, 'manifest.json')).read_text(encoding='utf-8') == json.dumps(manifest, indent=2) + '\n'
        print('Verified676 assets/22support files; original22-frame contact icons at1x/2x/3x; no files changed')
        return 0
    for path, data in prepared.items():
        destination = desktop_asset_path(target, path)
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_bytes(data)
    (desktop_asset_path(target, 'manifest.json')).write_bytes((json.dumps(manifest, indent=2) + '\n').encode())
    print('Imported2original TGS and6native frame atlases;788 assets/22support files')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
