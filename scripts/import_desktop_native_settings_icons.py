"""Import original pinned Settings menu icon masks without conversion."""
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
    assert manifest['tdesktop_commit'] == TD
    for entry in manifest['assets'] + manifest['support_files']:
        assert digest((desktop_asset_path(TARGET, entry['path'])).read_bytes()) == entry['sha256'], entry['path']
    prepared, records = {}, []
    for name, side in (('menu/network',24), ('menu/colors',24), ('settings/premium/features/feature_color_names',24), ('dialogs/dialogs_cancel_search',18), ('info/info_back',32), ('menu/payment_email',24), ('settings/photo',24), ('info/edit/links_link',32), ('stickers_reorder',20), ('history_file_download',32), ('menu/submenu_arrow',24), ('menu/export',24), ('menu/clear',24), ('menu/manage',24), ('menu/report',24), ('menu/boosts',24), ('menu/select',24), ('menu/save_image',24), ('menu/download',24), ('info/edit/links_copy',32), ('info/edit/links_share',32), ('info/edit/links_reactivate',32), ('info/edit/links_delete',32), ('info/edit/dotsmini',32), ('info/edit/roundbtn_plus',32), ('qr_mini',24),('limits/boost', 24),('settings/premium/features/feature_wallpaper', 24),('settings/premium/features/feature_custombg', 24),('settings/premium/features/feature_emoji_pack', 24),('settings/premium/features/feature_links2', 24),('settings/premium/features/feature_reactions', 24),('settings/premium/features/feature_status', 24),('settings/premium/features/feature_links', 24),('settings/premium/features/feature_stories', 24),('settings/premium/features/feature_voice', 24),('menu/translate', 24),('settings/premium/features/feature_off_sponsored', 24),('settings/premium/features/feature_color_profile', 24),('settings/premium/features/feature_profile_cover', 24),('info/edit/links_revoked',32)):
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
                                id=f'A-native-{name.replace("/","-")}-{scale}x', type='icon-mask', required=True,
                                license='Upstream Telegram Desktop resource bundle; see NOTICE.md',
                                source_evidence=(f'lib_ui2485c73fa0d5bd387a218461467d048ba7203f6a ui/widgets/widgets.style defaultMenuArrow; Telegram Desktop {TD}' if name=='menu/submenu_arrow' else f'Telegram Desktop {TD} window_peer_menu.cpp fillHistoryActions / menu_icons.style / dialogs.style / info.style / settings_information.cpp / edit_peer_usernames_list.cpp / ui/chat/chat.style'),
                                status='reused', handling_decision=f'Original PNG bytes and{side}px canvas unchanged.',
                                implementation_target='client/src/app_desktop/assets/native/' + path))
    for scale in (1,2,3):
        suffix='' if scale==1 else f'@{scale}x'
        source=f'Telegram/Resources/icons/overview_photo_check{suffix}.png'
        data=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source])
        image=Image.open(io.BytesIO(data)); assert image.size==(20*scale,14*scale)
        path=f'icons/overview_photo_check{suffix}.png'; prepared[path]=data
        records.append(dict(path=path,sha256=digest(data),bytes=len(data),source=source,source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',pixel_size=list(image.size),scale=scale,logical_offset=[4,8],logical_canvas=[29,29],id=f'A-native-wallpaper-check-{scale}x',type='icon-mask',required=True,license='Upstream Telegram Desktop resource bundle; see NOTICE.md',source_evidence='BackgroundBox / overview.style overviewCheck',status='reused',handling_decision='Original20x14 PNG bytes unchanged at1x/2x/3x.',implementation_target='client/src/app_desktop/assets/native/'+path))
    source='Telegram/Resources/icons/menu/share_off.svg'
    data=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source])
    path='icons/menu/share_off.svg'; prepared[path]=data
    records.append(dict(path=path,sha256=digest(data),bytes=len(data),source=source,
                        source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',source_sha256=digest(data),
                        id='A-native-header-share-off-vector',type='icon-svg',required=True,license='Upstream Telegram Desktop resource bundle; see NOTICE.md',
                        source_evidence='menu_icons.style menuIconShareOff requests original SVG at24x24; window_peer_menu.cpp addToggleNoForwards',
                        status='reused',handling_decision='Original vector bytes unchanged; Qt renders24px canvas separately at each DPR.',implementation_target='client/src/app_desktop/assets/native/'+path))
    source='Telegram/Resources/icons/plane_white.svg'
    data=subprocess.check_output(['git','-C',str(args.reference_root),'show',TD+':'+source])
    path='icons/plane_white.svg'; prepared[path]=data
    records.append(dict(path=path,sha256=digest(data),bytes=len(data),source=source,source_url=f'https://raw.githubusercontent.com/telegramdesktop/tdesktop/{TD}/{source}',source_sha256=digest(data),id='A-native-peer-qr-plane-vector',type='icon-svg',required=True,license='Upstream Telegram Desktop resource bundle; see NOTICE.md',source_evidence='peer_qr_box.cpp TelegramQr renders original plane_white.svg in the17.5percent center circle',status='reused',handling_decision='Original SVG bytes and1000px viewBox unchanged;Qt renders at requested output resolution.',implementation_target='client/src/app_desktop/assets/native/'+path))
    original = [entry for entry in manifest['assets'] if entry['path'] not in prepared]
    index = next(i for i, entry in enumerate(original) if entry['path'].startswith('icons/controls/'))
    manifest['assets'] = original[:index] + records + original[index:]
    manifest['asset_count'] = len(manifest['assets'])
    assert len({entry['path'] for entry in manifest['assets']}) == manifest['asset_count'] == 788
    icons = json.loads((desktop_asset_path(TARGET, 'icon-map.json')).read_text(encoding='utf-8'))
    icons['settings_network'] = 'menu/network'
    icons['settings_account_colors'] = 'menu/colors'
    icons['settings_account_color_pattern'] = 'settings/premium/features/feature_color_names'
    icons['sidebar_suggestion_close'] = 'dialogs/dialogs_cancel_search'
    icons['settings_back'] = 'info/info_back'
    icons['settings_account_phone'] = 'menu/phone'
    icons['settings_account_username'] = 'menu/payment_email'
    icons['settings_account_upload'] = 'settings/photo'
    icons['username_link'] = 'info/edit/links_link'
    icons['username_reorder'] = 'stickers_reorder'
    icons['download'] = 'history_file_download'
    icons['menu_submenu_arrow'] = 'menu/submenu_arrow'
    icons.update({'header_export':'menu/export','header_clear':'menu/clear','header_manage':'menu/manage','header_report':'menu/report','header_boost':'menu/boosts','header_no_share':'menu/share_off.svg','header_checklist':'menu/select'})
    icons.update(invite_copy='info/edit/links_copy',invite_share='info/edit/links_share',invite_reactivate='info/edit/links_reactivate',invite_delete='info/edit/links_delete',invite_more='info/edit/dotsmini',invite_create='info/edit/roundbtn_plus',qr_preview='qr_mini',qr_plane='plane_white.svg')
    icons.update({'boost_badge': 'limits/boost', 'boost_background': 'settings/premium/features/feature_wallpaper', 'boost_custom_background': 'settings/premium/features/feature_custombg', 'boost_custom_emoji': 'settings/premium/features/feature_emoji_pack', 'boost_link_icon': 'settings/premium/features/feature_links2', 'boost_reactions': 'settings/premium/features/feature_reactions', 'boost_status': 'settings/premium/features/feature_status', 'boost_links': 'settings/premium/features/feature_links', 'boost_stories': 'settings/premium/features/feature_stories', 'boost_transcribe': 'settings/premium/features/feature_voice', 'boost_translate': 'menu/translate', 'boost_no_ads': 'settings/premium/features/feature_off_sponsored', 'boost_profile_color': 'settings/premium/features/feature_color_profile', 'boost_profile_icon': 'settings/premium/features/feature_profile_cover'})
    icons['invite_revoked'] = 'info/edit/links_revoked'
    icons['boost_name_color'] = 'settings/premium/features/feature_color_names'
    icons.update(menu_save_image='menu/save_image',menu_download='menu/download',wallpaper_check='overview_photo_check')
    prepared['icon-map.json'] = (json.dumps(icons, indent=2) + '\n').encode()
    notice = (desktop_asset_path(TARGET, 'NOTICE.md')).read_text(encoding='utf-8')
    if '## Settings connection masks' not in notice:
        notice += (f'\n## Settings connection masks\n\nOriginal menu/network PNGs from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x on24px logical canvas, matching menuIconNetwork.\n'
                   'Run scripts/import_desktop_native_settings_icons.py with the pinned reference checkout.\n')
    if '## Invite link button masks' not in notice:
        notice += (f'\n## Invite link button masks\n\nOriginal32px info/edit/links_copy,links_share,links_reactivate,links_delete,dotsmini,roundbtn_plus PNGs from Telegram Desktop {TD}\nare preserved byte-for-byte at1x/2x/3x,including original transparent canvas.\n')
    prepared['NOTICE.md'] = notice.encode()
    if '## Username list masks' not in notice:
        notice += (f'\n## Username list masks\n\nOriginal info/edit/links_link and stickers_reorder PNGs from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x on32px/20px logical canvases.\n')
        prepared['NOTICE.md'] = notice.encode()
    if '## Account information masks' not in notice:
        notice += (f'\n## Account information masks\n\nOriginal menu/payment_email and settings/photo PNGs from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x on24px logical canvas.\n')
        prepared['NOTICE.md'] = notice.encode()
    if '## Settings back masks' not in notice:
        notice += (f'\n## Settings back masks\n\nOriginal info/info_back PNGs from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x on32px logical canvas.\n')
        prepared['NOTICE.md'] = notice.encode()
    if '## Sidebar suggestion close masks' not in notice:
        notice += (f'\n## Sidebar suggestion close masks\n\nOriginal dialogs/dialogs_cancel_search PNGs from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x on18px logical canvas.\n')
        prepared['NOTICE.md'] = notice.encode()
    if '## Account color masks' not in notice:
        notice += (f'\n## Account color masks\n\nOriginal menu/colors PNGs from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x on24px logical canvas, matching menuIconChangeColors.\n')
        prepared['NOTICE.md'] = notice.encode()
    if '## Color pattern masks' not in notice:
        notice += (f'\n## Color pattern masks\n\nOriginal settings/premium/features/feature_color_names PNGs from Telegram Desktop {TD}\n'
                   'are preserved byte-for-byte at1x/2x/3x on24px logical canvas, matching menuBlueIconColorNames.\n')
        prepared['NOTICE.md'] = notice.encode()
    if '## Document download masks' not in notice:
        notice += (f'\n## Document download masks\n\nOriginal history_file_download PNGs from Telegram Desktop {TD} retain their32px canvas and original bytes at1x/2x/3x.\n'
                   'ui/chat/chat.style historyFileInDownload and historyFileOutDownload use this mask; the document control paints it centered in its44px circle.\n')
        prepared['NOTICE.md'] = notice.encode()
    if '## Popup submenu arrow' not in notice:
        notice += (f'\n## Popup submenu arrow\n\nOriginal Telegram Desktop {TD} menu/submenu_arrow PNGs retain their24px canvas and bytes at1x/2x/3x. lib_ui2485c73fa0d5bd387a218461467d048ba7203f6a widgets.style defaultMenuArrow paints this full canvas, right6px and vertically centered.\n')
        prepared['NOTICE.md'] = notice.encode()
    for entry in manifest['support_files']:
        if entry['path'] in prepared:
            entry['sha256'] = digest(prepared[entry['path']])
    if '## Peer header menu masks' not in notice:
        notice += f'\n## Peer header menu masks\n\nOriginal export/clear/manage/report/boosts PNGs and original share_off.svg from Telegram Desktop {TD} are preserved at1x/2x/3x; window_peer_menu.cpp fillHistoryActions and menu_icons.style.\n'
        prepared['NOTICE.md'] = notice.encode()
        for entry in manifest['support_files']:
            if entry['path']=='NOTICE.md': entry['sha256']=digest(prepared['NOTICE.md'])
    if '## Peer checklist mask' not in notice:
        notice += f'\n## Peer checklist mask\n\nOriginal Telegram Desktop {TD} menu/select PNGs retain24px canvas and original bytes at1x/2x/3x; menuIconCreateTodoList and PeerData::canCreateTodoLists.\n'
        prepared['NOTICE.md'] = notice.encode()
        for entry in manifest['support_files']:
            if entry['path']=='NOTICE.md': entry['sha256']=digest(prepared['NOTICE.md'])
    if '## Boost feature masks' not in notice:
        notice += f'\n## Boost feature masks\n\nOriginal Telegram Desktop {TD} limits/boost and premium feature PNGs retain24px canvases and original bytes at1x/2x/3x; ui/boxes/boost_box.cpp and ui/effects/premium.style.\n'
        prepared['NOTICE.md'] = notice.encode()
        for entry in manifest['support_files']:
            if entry['path']=='NOTICE.md': entry['sha256']=digest(prepared['NOTICE.md'])
    prepared['manifest.json'] = (json.dumps(manifest, indent=2) + '\n').encode()
    for path, data in prepared.items():
        destination = desktop_asset_path(TARGET, path)
        if args.verify_only:
            assert destination.read_bytes() == data, path
        else:
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
    print(('Verified' if args.verify_only else 'Imported') + '788 assets/22support;126original settings/sidebar/account/document/menu/wallpaper/invite/QR/boost masks and2vectors')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
