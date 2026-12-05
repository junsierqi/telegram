"""Import original notification settings masks and Dino preview artwork."""
from __future__ import annotations
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET
from PIL import Image

if __package__:
    from .desktop_asset_paths import desktop_asset_path
else:
    from desktop_asset_paths import desktop_asset_path

ROOT = Path(__file__).resolve().parents[1]
TARGET = ROOT / 'client/src/app_desktop/assets/native'
TD = 'bf4f714036f21c750d535dab199c811b3f9bfdd4'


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

    def original(source, path):
        data = subprocess.check_output(['git', '-C', str(args.reference_root), 'show', TD + ':' + source])
        prepared[path] = data
        entry = dict(path=path, sha256=digest(data), bytes=len(data), source=source,
                     source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',
                     source_sha256=digest(data), id='A-native-' + path.replace('/', '-').replace('.', '-'),
                     required=True, license='Upstream Telegram Desktop resource bundle; see NOTICE.md and upstream LEGAL',
                     source_evidence=f'Telegram Desktop {TD} settings_notifications.cpp / settings.style / boxes.style / menu_icons.style',
                     status='reused', implementation_target='client/src/app_desktop/assets/native/' + path)
        records.append(entry)
        return data, entry

    for name, size in (('menu/dock_bounce', (24, 24)), ('menu/calls_receive', (24, 24)),
                       ('menu/mute_for', (24, 24)), ('menu/mute_for_plain', (24, 24)),
                       ('menu/sound_select', (24, 24)), ('menu/sound_disable', (24, 24)),
                       ('settings/add', (20, 20)), ('dialogs/dialogs_chat', (16, 10)),
                       ('dialogs/dialogs_channel', (12, 11)),
                       ('menu/group_reactions', (24, 24)), ('menu/unread', (24, 24)), ('monitor', (300, 229))):
        for scale in (1, 2, 3):
            suffix = '' if scale == 1 else f'@{scale}x'
            source = f'Telegram/Resources/icons/{name}{suffix}.png'
            data, entry = original(source, f'icons/{name}{suffix}.png')
            image = Image.open(io.BytesIO(data))
            assert image.size == (size[0] * scale, size[1] * scale)
            entry.update(type='icon-mask', pixel_size=list(image.size), scale=scale,
                         rgba_sha256=digest(image.convert('RGBA').tobytes()),
                         handling_decision=f'Original PNG bytes and {size[0]}x{size[1]} logical canvas unchanged.')
            if name.startswith('dialogs/'):
                entry['source_evidence'] = f'Telegram Desktop {TD} dialogs.style / window/notifications_manager_default.cpp'
    data, entry = original('Telegram/Resources/icons/settings/dino.svg', 'icons/settings/dino.svg')
    svg = ET.fromstring(data)
    assert svg.attrib['viewBox'] == '0 0 126 126'
    entry.update(type='image', view_box=[0, 0, 126, 126], render_logical_size=[36, 36],
                 handling_decision='Preserve original colored SVG bytes; render its full viewBox at source36px size without tinting.')
    data, entry = original('Telegram/Resources/art/logo_256_no_margin.png', 'art/logo_256_no_margin.png')
    logo = Image.open(io.BytesIO(data))
    assert logo.size == (256, 256)
    entry.update(type='image', pixel_size=[256, 256], rgba_sha256=digest(logo.convert('RGBA').tobytes()),
                 handling_decision='Original Window::LogoNoMargin image bytes; render at source36px/62px size.')
    positions = [i for i, entry in enumerate(manifest['assets']) if entry['path'] in prepared]
    insertion = min(positions, default=len(manifest['assets']))
    retained = [entry for entry in manifest['assets'] if entry['path'] not in prepared]
    manifest['assets'] = retained[:insertion] + records + retained[insertion:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({entry['path'] for entry in manifest['assets']}) == manifest['asset_count'] == 788
    icons = json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text(encoding='utf-8'))
    icons.update(notify_flash='menu/dock_bounce', notify_receive_calls='menu/calls_receive',
                 notify_reactions='menu/group_reactions', notify_monitor='monitor', notify_message_reactions='menu/unread',
                 notify_poll_votes='menu/create_poll', notify_tone='menu/sound_enable', notify_invite='menu/invite',
                 notify_mute_for='menu/mute_for', notify_mute_plain='menu/mute_for_plain',
                 notify_sound_select='menu/sound_select', notify_sound_disable='menu/sound_disable',
                 notify_customize='menu/customize', notify_upload_add='settings/add',
                 notify_group_type='dialogs/dialogs_chat', notify_channel_type='dialogs/dialogs_channel')
    prepared['icon-map.json'] = (json.dumps(icons, indent=2) + '\n').encode()
    notice = (desktop_asset_path(TARGET, 'NOTICE.md')).read_text(encoding='utf-8')
    if '## Notification controls and preview artwork' not in notice:
        notice += (f'\n## Notification controls and preview artwork\n\nOriginal dock_bounce, calls_receive, group_reactions, unread and monitor PNG masks from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x, including the300x229 monitor canvas. The original126x126 Dino SVG\n'
                   'retains all vector colors and paths and renders at source36px size. No redraw or image resampling.\n'
                   'Run scripts/import_desktop_native_notifications.py with the pinned checkout.\n')
    if '## Notification sample logo' not in notice:
        notice += f'\n## Notification sample logo\n\nOriginal Telegram Desktop {TD} art/logo_256_no_margin.png (256x256) is preserved byte-for-byte for the notification sample and anonymous preview avatar.\n'
    if '## Notification mute menu masks' not in notice:
        notice += f'\n## Notification mute menu masks\n\nOriginal Telegram Desktop {TD} menu/mute_for, mute_for_plain, sound_select and sound_disable PNGs retain their24px canvas at1x/2x/3x and original bytes.\n'
    if '## Ringtone upload add masks' not in notice:
        notice += f'\n## Ringtone upload add masks\n\nOriginal Telegram Desktop {TD} settings/add PNGs retain their20px canvas at1x/2x/3x and original bytes. settings_common.cpp paints them on a20px round windowBgActive background.\n'
    if '## Notification title type masks' not in notice:
        notice += f'\n## Notification title type masks\n\nOriginal Telegram Desktop {TD} dialogs/dialogs_chat (16x10) and dialogs/dialogs_channel (12x11) retain their non-square canvases and original bytes at1x/2x/3x. dialogs.style applies1,4 /3,4 offsets and3px skip in notification titles.\n'
    if '## Notification artwork source refresh' not in notice:
        notice += (f'\n## Notification artwork source refresh\n\nThe notification resource group is now pinned to Telegram Desktop v7.4.4 ({TD}).\n'
                   'The original Dino SVG removes the former SVG mask, allowing Qt 6.11.3 to render the vector paths sharply at high DPI.\n'
                   'The other 37 notification masks and anonymous-logo resource retain identical bytes. The 126px viewBox and 36px display size are unchanged.\n'
                   'Per-resource manifest entries identify this source; unrelated resource groups retain their existing provenance.\n')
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
    print(('Verified' if args.verify_only else 'Imported') + '788 assets/22support;38original notification settings/title resources')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
