"""Reproduce pinned Story toast Lottie samples without a runtime renderer."""
from pathlib import Path
import argparse
import gzip
import hashlib
import json
import os
import subprocess
import tempfile
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path, catalog_file_names
else:
    from desktop_asset_paths import desktop_asset_path, catalog_file_names

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'client/src/app_desktop/assets/application/story_toasts'
TD = 'bf4f714036f21c750d535dab199c811b3f9bfdd4'
UI = 'caaa3f1eb20bab7ef838c6aea35db2397e8f3f07'
LOTTIE = 'fbb922c30b7c30ba17ad5fd4fcb989eadd620062'
RL = '8c69fc20cf2e150db304311f1233a4b55a8892d7'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def read(repo, pin, name):
    data = subprocess.check_output(['git', '-C', str(repo), 'show', pin + ':' + name])
    subprocess.run(['git', '-C', str(repo), 'diff', '--quiet', 'HEAD', '--', name], check=True)
    actual = (repo / name).read_bytes()
    if name.endswith('.tgs'):
        assert actual == data, name
    else:
        assert actual.decode('utf-8-sig').replace('\r\n', '\n') == data.decode('utf-8-sig').replace('\r\n', '\n'), name
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', type=Path, required=True)
    parser.add_argument('--lib-ui-root', type=Path, required=True)
    parser.add_argument('--lib-lottie-root', type=Path, required=True)
    parser.add_argument('--renderer-repo', type=Path, required=True)
    parser.add_argument('--renderer', type=Path, required=True)
    parser.add_argument('--verify-only', action='store_true')
    args = parser.parse_args()
    for repo, pin in [(args.reference_root, TD), (args.lib_ui_root, UI), (args.lib_lottie_root, LOTTIE), (args.renderer_repo, RL)]:
        assert subprocess.check_output(['git', '-C', str(repo), 'rev-parse', 'HEAD'], text=True).strip() == pin
    sources = []
    for repo, pin, names in [
        (args.reference_root, TD, ['Telegram/SourceFiles/media/stories/media_stories_controller.cpp', 'Telegram/SourceFiles/media/view/media_view.style', 'Telegram/SourceFiles/data/data_stories.h']),
        (args.lib_ui_root, UI, ['ui/toast/toast_widget.cpp', 'ui/toast/toast.h', 'ui/widgets/widgets.style', 'ui/basic.style']),
        (args.lib_lottie_root, LOTTIE, ['lottie/lottie_toast_icon.cpp', 'lottie/lottie_icon.cpp']),
    ]:
        for name in names:
            sources.append(dict(path=name, commit=pin, sha256=digest(read(repo, pin, name))))
    tools = {name: digest((desktop_asset_path(TARGET, name)).read_bytes()) for name in ['tools/export.cpp', 'tools/CMakeLists.txt']}
    payload = {}
    animations = []
    env = os.environ.copy()
    env['PATH'] = 'C:/Qt/6.11.3/msvc2022_64/bin;' + str(args.renderer_repo.parent / 'build/out/Release') + ';' + env.get('PATH', '')
    with tempfile.TemporaryDirectory(prefix='story-toast-source-') as temporary:
        folder = Path(temporary)
        for name in ['pin', 'unpin']:
            source = 'Telegram/Resources/animations/toast/' + name + '.tgs'
            compressed = read(args.reference_root, TD, source)
            raw = gzip.decompress(compressed)
            document = json.loads(raw)
            assert tuple(document[k] for k in ['w', 'h', 'fr', 'ip', 'op']) == (512, 512, 60, 0, 120)
            payload[name + '.tgs'] = compressed
            (folder / (name + '.json')).write_bytes(raw)
            subprocess.run([str(args.renderer.resolve()), str(folder / (name + '.json')), str(folder), name], env=env, check=True, capture_output=True, timeout=120)
            atlases = []
            for scale in range(1, 9):
                filename = name + '@' + str(scale) + 'x.png'
                data = (folder / filename).read_bytes()
                image = Image.open(folder / filename).convert('RGBA')
                assert image.size == (200 * scale, 120 * scale)
                payload[filename] = data
                atlases.append(dict(path=filename, scale=scale, size=list(image.size), sha256=digest(data), rgba_sha256=digest(image.tobytes())))
            animations.append(dict(name=name, source=source, source_sha256=digest(compressed), json_sha256=digest(raw), atlases=atlases))
    manifest = dict(schema='native-story-toast-art/v1', tdesktop_commit=TD, lib_ui_commit=UI, lib_lottie_commit=LOTTIE, rlottie_commit=RL, sources=sources, tools=tools, source_frame_count=120, source_frame_rate=60, frame_count=60, frame_rate=30, source_frame_step=2, one_shot_duration_ms=1967, logical_canvas=[20, 20], atlas_grid=[10, 6], animations=animations)
    payload['manifest.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    payload['NOTICE.md'] = (f'# Story toast artwork\n\nOriginal pin.tgs and unpin.tgs from Telegram Desktop {TD}; GPL-3.0-or-later. See https://github.com/telegramdesktop/tdesktop/blob/{TD}/LEGAL.\n\nThe pinned Lottie toast consumer requests20px icons and limitFps. Preserve its60 samples from source frames0,2,..118 at30fps,1967ms one-shot duration and unchanged white RGBA. Atlases cover integer DPR1..8; runtime selects the ceiling DPR. Source animations, consumers, tools and PNG/RGBA hashes are recorded in manifest.json. Pinned rlottie {RL} is build-only; no renderer DLL is added to the application.\n').encode()
    if args.verify_only:
        assert catalog_file_names(TARGET) == set(payload) | set(tools)
        for name, data in payload.items():
            assert (desktop_asset_path(TARGET, name)).read_bytes() == data, name
    else:
        for name, data in payload.items():
            (desktop_asset_path(TARGET, name)).write_bytes(data)
    print(('Verified' if args.verify_only else 'Imported') + ' original Story toast artwork:2TGS/16atlases,60samples30fps20px,DPR1..8,source RGBA preserved')


if __name__ == '__main__':
    main()
