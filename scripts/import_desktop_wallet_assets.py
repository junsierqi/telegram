"""Import pinned 7.4.4 Wallet overview SVGs without changing the legacy pack."""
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
}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root', required=True, type=Path)
    parser.add_argument('--verify-only', action='store_true')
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
    payload['NOTICE.md'] = (
        '# Wallet overview resources\n\n'
        f'Original Telegram Desktop v7.4.4, commit {PIN}.\n'
        'The four SVG resources are unchanged upstream bytes, copyright their Telegram Desktop authors.\n'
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
        print('Verified four original Wallet overview SVGs and provenance; legacy pack unchanged.')
    else:
        TARGET.mkdir(parents=True, exist_ok=True)
        for name, data in payload.items():
            (TARGET / name).write_bytes(data)
        print('Imported four original Wallet overview SVGs with pinned provenance.')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
