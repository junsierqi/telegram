"""Import source-consumed shared control masks and fonts with separate provenance."""
from pathlib import Path
import argparse,hashlib,json,subprocess

ROOT=Path(__file__).resolve().parents[1]
PIN='bf4f714036f21c750d535dab199c811b3f9bfdd4'
UI_PIN='caaa3f1eb20bab7ef838c6aea35db2397e8f3f07'
TARGET=ROOT/'client/src/app_desktop/assets/application/controls'

def read(root,pin,path):
    git=['git','-C',str(root)]
    assert subprocess.check_output(git+['rev-parse','HEAD'],text=True).strip()==pin
    data=subprocess.check_output(git+['show',pin+':'+path])
    if path.endswith('.svg'):
        subprocess.run(git+['diff','--quiet','--',path],check=True)
        assert (root/path).read_text(encoding='utf-8-sig')==data.decode('utf-8-sig').replace('\r\n','\n'),path
    else:
        assert (root/path).read_bytes()==data,path
    return data

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference-root',required=True,type=Path)
    parser.add_argument('--lib-ui-root',required=True,type=Path)
    parser.add_argument('--verify-only',action='store_true')
    args=parser.parse_args();payload={};assets=[];styles=[]
    for path,needles in {
        'Telegram/SourceFiles/chat_helpers/chat_helpers.style':['"chat/input_attach"','"history_down_arrow"','"history_down_circle"','"history_down_shadow"','"history_stash_bubble-40x40"','"history_stash_arrow-40x40"','"local_storage/photos-64x64"','"local_storage/documents-64x64"'],
        'Telegram/SourceFiles/editor/editor.style':['"photo_editor/rotate-flip_horizontal"','"menu/tabs_undo-24x24"','"menu/tabs_redo-24x24"','"photo_editor/ratio-23x23"'],
        'Telegram/SourceFiles/editor/photo_editor_controls.cpp':['_cropRatioButton(data.keepAspectRatio','add(tr::lng_photo_editor_crop_original','add(u"16:9"_q','add(tr::lng_photo_editor_crop_free'],
        'Telegram/SourceFiles/editor/editor_crop.cpp':['QRectF OriginalCrop','void Crop::performCrop','void Crop::setAspectRatio'],
        'Telegram/SourceFiles/media/view/media_view.style':['mediaviewMenu: Menu(menuWithIcons)','itemBg: groupCallMenuBg','mediaviewPopupMenu: PopupMenu(defaultPopupMenu)'],
        'Telegram/SourceFiles/media/player/media_player.style':['mediaPlayerMenuCheck: icon {{ "player/player_check", mediaPlayerActiveFg }}'],
        'Telegram/SourceFiles/ui/menu_icons.style':['menuIconCancel: icon {{ "menu/cancel", menuIconColor }}','menuIconEdit: icon {{ "menu/edit", menuIconColor }}'],
        'Telegram/SourceFiles/ui/chat/attach/attach_prepare.cpp':['bool PreparedFile::isVideoFile() const','&& !v::get<Video>(information->media).isGifv'],
        'Telegram/SourceFiles/ui/effects/premium.style':['"limits/chats"','premiumInfographicPadding: margins(0px, 10px, 0px, 15px)','defaultPremiumBubble: PremiumBubble'],
        'Telegram/SourceFiles/ui/chat/chat_style.style':['historyFileInPlay: icon {{ "history_file_play", historyFileInIconFg }}'],
    }.items():
        data=subprocess.check_output(['git','-C',str(args.reference_root),'show',PIN+':'+path])
        subprocess.run(['git','-C',str(args.reference_root),'diff','--quiet','--',path],check=True)
        assert (args.reference_root/path).read_text(encoding='utf-8-sig')==data.decode('utf-8-sig').replace('\r\n','\n')
        assert all(needle in data.decode() for needle in needles),path
        styles.append(dict(path=path,sha256=hashlib.sha256(data).hexdigest()))
    for path,needles in {
        'ui/widgets/widgets.style':['menuWithIcons: Menu(defaultMenu)','itemPadding: margins(54px, 8px, 17px, 8px)','scrollPadding: margins(0px, 8px, 0px, 8px)'],
        'ui/colors.palette':['groupCallMenuBg: #292d33','groupCallMenuBgOver: #343940','groupCallMembersFg: #ffffff'],
    }.items():
        data=read(args.lib_ui_root,UI_PIN,path)
        assert all(needle in data.decode() for needle in needles),path
        styles.append(dict(path=path,repository='lib_ui',commit=UI_PIN,sha256=hashlib.sha256(data).hexdigest()))
    def add(name,source,lib=False):
        data=read(args.lib_ui_root if lib else args.reference_root,UI_PIN if lib else PIN,source)
        payload[name]=data
        assets.append(dict(path=name,source=source,repository='lib_ui' if lib else 'tdesktop',commit=UI_PIN if lib else PIN,sha256=hashlib.sha256(data).hexdigest(),license='Apache-2.0' if lib else 'GPL-3.0-or-later'))
    for source,name in [('chat/input_attach','input_attach'),('history_down_arrow','history_down_arrow'),('history_down_circle','history_down_circle'),('history_down_shadow','history_down_shadow')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/{source}{suffix}.png')
    for name in ('document','image'):
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(f'history_file_{name}{suffix}.png',f'Telegram/Resources/icons/history_file_{name}{suffix}.png')
    for scale in (1,2,3):
        suffix='' if scale==1 else f'@{scale}x'
        add(f'history_file_play{suffix}.png',f'Telegram/Resources/icons/history_file_play{suffix}.png')
    for name,source in [('video_editor_gif','photo_editor/gif'),('video_editor_play','player/player_play')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/{source}{suffix}.png')
    for name,source in [('drag_files','local_storage/documents'),('drag_media','local_storage/photos')]:
        add(name+'.svg',f'Telegram/Resources/icons/{source}.svg')
    for scale in (1,2,3):
        suffix='' if scale==1 else f'@{scale}x'
        add(f'premium_limit_chats{suffix}.png',f'Telegram/Resources/icons/limits/chats{suffix}.png')
    for name in ('more','cross'):
        add(f'send_media_{name}.svg',f'Telegram/Resources/icons/send_media/send_media_{name}.svg')
    for name in ('undo','redo'):
        add(f'photo_{name}.svg',f'Telegram/Resources/icons/menu/tabs_{name}.svg')
    add('photo_crop_ratio.svg','Telegram/Resources/icons/photo_editor/ratio.svg')
    for scale in (1,2,3):
        suffix='' if scale==1 else f'@{scale}x'
        add(f'photo_cover_clear{suffix}.png',f'Telegram/Resources/icons/menu/cancel{suffix}.png')
    for name in ('bubble','arrow'):
        add(f'history_stash_{name}.svg',f'Telegram/Resources/icons/history_stash_{name}.svg')
    for name in ('Regular','Italic','SemiBold','SemiBoldItalic'):
        add(f'fonts/OpenSans-{name}.ttf',f'fonts/OpenSans-{name}.ttf',True)
    payload['manifest.json']=(json.dumps(dict(upstream_commit=PIN,lib_ui_commit=UI_PIN,style_consumers=styles,assets=assets),indent=2)+'\n').encode()
    payload['NOTICE.md']=(f'# Shared desktop controls\n\nOriginal Telegram Desktop resources at {PIN}; GPL-3.0-or-later.\n'
        f'Original Open Sans fonts from lib_ui {UI_PIN}; Apache-2.0.\n'
        'Masks and fonts are unchanged upstream bytes. The older reference resource archive is preserved separately.\n'
        f'See https://github.com/telegramdesktop/tdesktop/blob/{PIN}/LEGAL and the embedded Open Sans license records.\n').encode()
    if args.verify_only:
        assert {p.relative_to(TARGET).as_posix() for p in TARGET.rglob('*') if p.is_file()}==set(payload)
        for name,data in payload.items():assert (TARGET/name).read_bytes()==data,name
    else:
        for name,data in payload.items():
            file=TARGET/name;file.parent.mkdir(parents=True,exist_ok=True);file.write_bytes(data)
    print('Verified' if args.verify_only else 'Imported',len(assets),'current source control/font assets with separate provenance.')

if __name__=='__main__':main()
