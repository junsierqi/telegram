"""Import pinned Wallet resources and reproducible animation atlases."""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'client/src/app_desktop/assets/application/wallet'
PIN = 'bf4f714036f21c750d535dab199c811b3f9bfdd4'
SOURCES = {
    'instant.svg': 'Telegram/Resources/icons/menu/send_instantly.svg',
    'fees.svg': 'Telegram/Resources/icons/menu/no_fees.svg',
    'chain.svg': 'Telegram/Resources/icons/menu/blockchain_verified.svg',
    'mark.svg': 'Telegram/Resources/icons/payments/ton_emoji_body.svg',
    'currency.png': 'Telegram/Resources/icons/menu/ip_address.png',
    'currency@2x.png': 'Telegram/Resources/icons/menu/ip_address@2x.png',
    'currency@3x.png': 'Telegram/Resources/icons/menu/ip_address@3x.png',
    'help.png': 'Telegram/Resources/icons/menu/faq.png',
    'help@2x.png': 'Telegram/Resources/icons/menu/faq@2x.png',
    'help@3x.png': 'Telegram/Resources/icons/menu/faq@3x.png',
    'gram.tgs': 'Telegram/Resources/animations/gram.tgs',
}
FRAME_HASHES = {
    'gram@1x.png': 'cefa40d684eed52a37059cc4da4649f87eb467ab3b6d862800fded1631d5b9bd',
    'gram@2x.png': '7daaa2aca6f6f191deb7758ee4d1759b30f07fa66c96a1d2369b10a9bef028e2',
    'gram@3x.png': 'df22bb7ed1a29c1568f690ce51daf13e23be75055452539a671ba0e1c05ee676',
}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', required=True, type=Path)
    parser.add_argument('--verify-only', action='store_true')
    parser.add_argument('--frames-dir', type=Path, default=ROOT/'artifacts/native-wallet-renderer/frames')
    args = parser.parse_args()
    git = ['git', '-C', str(args.reference_root)]
    assert subprocess.check_output(git + ['rev-parse', 'HEAD'], text=True).strip() == PIN
    assert subprocess.run(git + ['diff', '--quiet', 'HEAD', '--', *SOURCES.values()]).returncode == 0
    payload = {}
    assets = []
    for name, source in SOURCES.items():
        data = subprocess.check_output(git + ['show', PIN + ':' + source])
        payload[name] = data
        assets.append(dict(path=name, upstream_path=source, upstream_commit=PIN,
                           sha256=hashlib.sha256(data).hexdigest(), bytes=len(data),
                           source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{PIN}/{source}',
                           license='GPL-3.0-or-later', status='reused'))
    recipes = {str(p.relative_to(ROOT)).replace('\\','/'): hashlib.sha256(p.read_bytes()).hexdigest()
               for p in (ROOT/'scripts/native_wallet_renderer/export.cpp', ROOT/'scripts/native_wallet_renderer/CMakeLists.txt')}
    for name, expected in FRAME_HASHES.items():
        data = ((TARGET if args.verify_only else args.frames_dir)/name).read_bytes()
        assert hashlib.sha256(data).hexdigest() == expected, name
        payload[name] = data
        assets.append(dict(path=name, sha256=expected, bytes=len(data), status='source-rendered',
            upstream_commit=PIN, upstream_path=SOURCES['gram.tgs'], license='GPL-3.0-or-later',
            frames=121, fps=60, logical_side=52, renderer_commit='8c69fc20cf2e150db304311f1233a4b55a8892d7',
            renderer_sources=recipes, renderer_qt='6.11.0'))
    payload['animation.json'] = (json.dumps(dict(frames=121,fps=60,side=52),indent=2)+'\n').encode()
    assets.append(dict(path='animation.json',sha256=hashlib.sha256(payload['animation.json']).hexdigest(),
                       bytes=len(payload['animation.json']),status='derived-metadata'))
    payload['NOTICE.md'] = (
        '# Wallet overview resources\n\n'
        f'Original Telegram Desktop v7.4.4, commit {PIN}.\n'
        'The four SVGs,six menu masks and gram.tgs are unchanged upstream bytes, copyright their Telegram Desktop authors.\n'
        'The three 52px animation atlases render all 121 frames at 60 fps and 1/2/3x with pinned rlottie 8c69fc20 and retained Qt6.11.0.\n'
        'This offline renderer SDK is not the client runtime, which uses Qt6.11.3.\n'
        'License: GPL-3.0-or-later; see https://github.com/telegramdesktop/tdesktop/blob/' + PIN + '/LEGAL.\n'
        'The brand card gradient in desktop_widgets.cpp is adapted from wallet/wallet_card_gradient.cpp\n'
        'at this same commit, under the same upstream license.\n'
        'These resources do not replace the user-selected drawer wallet outline.\n'
    ).encode()
    payload['manifest.json'] = (json.dumps(dict(upstream_commit=PIN, assets=assets,
        notice_sha256=hashlib.sha256(payload['NOTICE.md']).hexdigest()), indent=2) + '\n').encode()
    if args.verify_only:
        assert {p.name for p in TARGET.iterdir() if p.is_file()} == set(payload)
        for name, data in payload.items():
            assert (TARGET / name).read_bytes() == data, name
        print('Verified Wallet SVGs,menu masks,TGS,three121-frame atlases andprovenance;legacy pack unchanged.')
    else:
        TARGET.mkdir(parents=True, exist_ok=True)
        for name, data in payload.items():
            (TARGET / name).write_bytes(data)
        print('Imported Wallet resources and121-frame original animation withpinned provenance.')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
