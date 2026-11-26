"""Import source-consumed shared control masks and fonts with separate provenance."""
from pathlib import Path
import argparse,hashlib,json,re,subprocess

ROOT=Path(__file__).resolve().parents[1]
PIN='bf4f714036f21c750d535dab199c811b3f9bfdd4'
UI_PIN='caaa3f1eb20bab7ef838c6aea35db2397e8f3f07'
BASE_PIN='42a0e5dd634e638de7115e5a4cfcdd72786853a3'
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
    parser.add_argument('--lib-base-root',type=Path,help='pinned lib_base checkout; defaults beside lib_ui')
    parser.add_argument('--verify-only',action='store_true')
    args=parser.parse_args();payload={};assets=[];styles=[]
    for path,needles in {
        'Telegram/SourceFiles/ui/effects/credits.style':['starIconEmoji: IconEmoji', '"payments/premium_emoji"', 'padding: margins(4px, 1px, 4px, 0px)'],
        'Telegram/SourceFiles/chat_helpers/chat_helpers.style':['"chat/input_attach"','"history_down_arrow"','"history_down_circle"','"history_down_shadow"','"history_stash_bubble-40x40"','"history_stash_arrow-40x40"','"local_storage/photos-64x64"','"local_storage/documents-64x64"','"chat/large_zip-64x64"'],
        'Telegram/SourceFiles/chat_helpers/tabbed_selector.cpp':['std::unique_ptr<Ui::TabbedSearch> MakeSearch(', 'result->queryValue('],
        'Telegram/SourceFiles/chat_helpers/stickers_list_footer.cpp':['std::vector<EmojiPtr> SearchEmoji(', 'Ui::Emoji::Find(entry)', 'keywords.queryMine(entry, exact)'],
        'Telegram/SourceFiles/ui/controls/tabbed_search.cpp':['SearchWithGroups::initField()', 'kDebounceTimeout', 'SearchWithGroups::debouncedQueryValue()'],
        'Telegram/SourceFiles/chat_helpers/emoji_list_widget.cpp':['void EmojiListWidget::setupSearch()', 'void EmojiListWidget::applyNextSearchQuery()'],
        'Telegram/SourceFiles/history/history_drag_area.cpp':['ArchiveDragState','PhotoAreaSendsMedia(*attachDragState)','&st::dragIconArchive'],
        'Telegram/SourceFiles/history/view/history_view_top_bar_widget.cpp':['auto nametop = st::topBarArrowPadding.top()','st::msgNameStyle','st::historySavedFont'],
        'Telegram/SourceFiles/info/info.style':['topBarHeight: 54px','topBarArrowPadding: margins(39px, 8px, 17px, 8px)','infoIconMediaStoriesArchive: icon {{ "info/info_stories_archive", infoIconFg }}','infoStoriesAboutArchivePadding: margins(22px, 12px, 22px, 12px)'],
        'Telegram/SourceFiles/info/profile/info_profile_top_bar.cpp':['void TopBar::createTabSelectionBar()', 'void TopBar::updateTabSelectionGeometry()', '_st(st::infoTopBar)', 'QWidget::setMinimumHeight(st::infoLayerTopBarHeight)'],
        'Telegram/SourceFiles/info/stories/info_stories_inner_widget.cpp':['InnerWidget::makeArchiveButton()', 'InnerWidget::createAboutArchive()', 'rpl::mappers::_1 > 0'],
        'Telegram/SourceFiles/data/data_stories.cpp':['Stories::savedStateChanged(', 'InsertSorted(archive->ids.list, id)'],
        'Telegram/SourceFiles/overview/overview.style':['overviewVideoStatusMargin: 3px','overviewVideoStatusPadding: point(6px, 0px)','overviewVideoStatusRadius: 4px','overviewVideoPlay: icon {{ \"overview_video_play\", historyFileThumbIconFg }}'],
        'Telegram/SourceFiles/overview/overview_layout.cpp':['if (!selected && !context->selecting && radialOpacity < 1.)','FormatDurationText('],
        'Telegram/SourceFiles/media/stories/media_stories_header.cpp':['void Header::createPlayPause()', 'void Header::createVolumeToggle()', 'kVolumeHideTimeoutShort = crl::time(20)', 'kVolumeHideTimeoutLong = crl::time(200)'],
        'Telegram/SourceFiles/media/view/media_view_playback_controls.cpp':['void PlaybackControls::resizeEvent(', 'void PlaybackControls::handleSeekProgress(', 'void PlaybackControls::handleSeekFinished(', 'auto minus = QChar(8722)'],
        'Telegram/SourceFiles/media/view/media_view_overlay_widget.cpp':['void OverlayWidget::refreshClipControllerGeometry()', 'void OverlayWidget::saveAs()', 'tr::lng_mediaview_copy_frame(tr::now)'],
        'Telegram/SourceFiles/ui/widgets/continuous_sliders.cpp':['void MediaSlider::paintEvent(', 'void ContinuousSlider::wheelEvent(', 'kByWheelFinishedTimeout = 1000'],
        'Telegram/SourceFiles/media/player/media_player_dropdown.cpp':['void FillSpeedMenu(', 'kSpeedDebounceTimeout = crl::time(1000)', 'void SpeedController::fillMenu('],
        'Telegram/SourceFiles/media/player/media_player_button.cpp':['void SettingsButton::prepareFrame()', 'void SettingsButton::paintBadge('],
        'Telegram/SourceFiles/media/media_common.h':['kSpeedMin = 0.5', 'kSpeedMax = 2.5'],
        'Telegram/SourceFiles/media/view/media_view_pip.cpp':['void PipPanel::init()', 'void Pip::setupButtons()', 'void Pip::paintPlaybackProgress(', 'void Pip::handleDoubleClick('],
        'Telegram/SourceFiles/media/view/media_view_pip_raster.cpp':['void Pip::RendererSW::paintFade(', 'void Pip::RendererSW::paintButton('],
        'Telegram/SourceFiles/media/stories/media_stories_controller.cpp':['Controller::toggleInProfileRequested(', '!= Data::kStoriesAlbumIdArchive)'],
        'Telegram/SourceFiles/ui/chat/chat.style':['msgNameStyle: semiboldTextStyle','historySavedFont: font(semibold 14px)'],
        'Telegram/SourceFiles/ui/controls/compose_ai_button_factory.cpp':['PreparedList PrepareTextAsFile','kSendAsFilePasteMultiplier = 8','u"message.txt"_q'],
        'Telegram/SourceFiles/core/mime_type.cpp':['NameType DetectNameType','static const auto kImage = SplitExtensions','static const auto kVideo = SplitExtensions','application/x-moz-nativeimage','application/x-td-use-jpeg'],
        'Telegram/SourceFiles/boxes/send_files_box.cpp':['void SendFilesBox::setupDragArea()','DragState::FilesArchive','return addFiles(data);','constexpr auto kStashFilesLimit = 100'],
        'Telegram/SourceFiles/storage/storage_media_prepare.cpp':['MimeDataState ComputeMimeDataState','filesize > Images::kReadBytesLimit','mime == u"image/gif"_q'],
        'Telegram/SourceFiles/data/data_premium_limits.cpp':['appConfigLimit("message_length_limit_default", 4096)','appConfigLimit("message_length_limit_premium", 8192)'],
        'Telegram/SourceFiles/chat_helpers/message_field.cpp':['constexpr auto kCodeLanguageLimit = 32','field->setPreCache','field->setBlockquoteCache','void EditLinkBox','void EditCodeLanguageBox'],
        'Telegram/SourceFiles/settings/settings.style':['settingsAddReplyField: InputField(defaultInputField)','textMargins: margins(0px, 10px, 32px, 2px)'],
        'Telegram/SourceFiles/boxes/boxes.style':['markdownLinkFieldPadding: margins(22px, 0px, 22px, 10px)','"premium/star-11x11"','"chat/refresh-24x24"','"menu/timer_off-24x24"','peerQrPillStarBox: 14px'],
        'Telegram/SourceFiles/ui/boxes/peer_qr_box.cpp':['void SetupFreeCodes(','void SaveAppearance(','tr::lng_no_paid_token_menu_restore(tr::now)'],
        'Telegram/SourceFiles/ui/chat/chat_style.cpp':['void EnsurePreCache','cache->bg.setAlpha(kDefaultBgOpacity * 255)','QColor(0, 0, 0, 192)'],
        'Telegram/SourceFiles/ui/chat/chat_style.h':['kDefaultBgOpacity = 0.12','kDefaultOutline1Opacity = 0.9','kDefaultOutline2Opacity = 0.3','kDefaultOutline3Opacity = 0.6'],
        'Telegram/Resources/langs/lang.strings':['"lng_menu_formatting" = "Formatting"','"lng_menu_formatting_blockquote" = "Quote"','"lng_formatting_code_auto" = "Auto-Detect"'],
        'Telegram/SourceFiles/editor/editor.style':['"photo_editor/rotate-flip_horizontal"','"menu/tabs_undo-24x24"','"menu/tabs_redo-24x24"','"photo_editor/ratio-23x23"'],
        'Telegram/SourceFiles/editor/photo_editor_controls.cpp':['_cropRatioButton(data.keepAspectRatio','add(tr::lng_photo_editor_crop_original','add(u"16:9"_q','add(tr::lng_photo_editor_crop_free'],
        'Telegram/SourceFiles/editor/editor_crop.cpp':['QRectF OriginalCrop','void Crop::performCrop','void Crop::setAspectRatio'],
        'Telegram/SourceFiles/media/view/media_view.style':['mediaviewMenu: Menu(menuWithIcons)','itemBg: groupCallMenuBg','itemFg: groupCallMembersFg','itemFgDisabled: groupCallMemberNotJoinedStatus','mediaviewPopupMenu: PopupMenu(defaultPopupMenu)','storiesMaxSize: size(540px, 960px)','storiesControlSize: 64px','storiesLeft: icon {{ "stories/next-flip_horizontal", mediaviewControlFg }}','storiesRight: icon {{ "stories/next", mediaviewControlFg }}'],
        'Telegram/SourceFiles/media/player/media_player.style':['mediaPlayerMenuCheck: icon {{ "player/player_check", mediaPlayerActiveFg }}'],
        'Telegram/SourceFiles/ui/menu_icons.style':['menuIconCancel: icon {{ "menu/cancel", menuIconColor }}','menuIconEdit: icon {{ "menu/edit", menuIconColor }}','menuIconWhenOnline: icon {{ "menu/send_when_online", menuIconColor }}','mediaMenuIconDownload: icon {{ "menu/download", mediaviewMenuFg }}','mediaMenuIconShowAll: icon {{ "menu/all_media", mediaviewMenuFg }}','mediaMenuIconCopy: icon {{ "menu/copy", mediaviewMenuFg }}','mediaMenuIconSaveStory: icon {{ "menu/stories_save", mediaviewMenuFg }}','mediaMenuIconArchiveStory: icon {{ "menu/archive", mediaviewMenuFg }}'],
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
        'ui/basic.style':['fsize: 13px','semiboldFont: font(fsize semibold)','semiboldTextStyle: TextStyle(defaultTextStyle)'],
        'ui/widgets/tooltip.cpp':['ImportantTooltip::toggleAnimated(', 'anim::easeOutCirc', 'ImportantTooltip::countPosition()'],
        'ui/wrap/fade_wrap.cpp':['wrapped()->hide();', '_duration(st::fadeWrapDuration)'],
        'ui/image/image_prepare.h':['kReadBytesLimit = 64 * 1024 * 1024',"kReadMaxArea = 12'032 * 9'024"],
        'ui/widgets/widgets.style':['menuWithIcons: Menu(defaultMenu)','itemPadding: margins(54px, 8px, 17px, 8px)','scrollPadding: margins(0px, 8px, 0px, 8px)', 'callShadow: Shadow {', 'callShadowExtend: margins(9px, 8px, 9px, 10px)'],
        'ui/colors.palette':['groupCallMenuBg: #292d33','groupCallMenuBgOver: #343940','groupCallMembersFg: #ffffff'],
        'ui/widgets/fields/input_field.cpp':['_inner->setAcceptRichText(false)','QMimeData *InputField::createMimeDataFromSelectionInner','void InputField::addMarkdownActions','void SetBlockMargins','toggleSelectionMarkdown(action.tag)'],
        'ui/widgets/fields/input_field.h':['kClearFormatSequence = QKeySequence("ctrl+shift+n")','kSpoilerSequence = QKeySequence("ctrl+shift+p")'],
        'ui/widgets/fields/custom_field_object.cpp':['constexpr auto kSpoilerHiddenOpacity = 0.5','void CustomFieldObject::refreshSpoilerShown','st::fadeWrapDuration'],
        'ui/layers/layers.style':['boxWidth: 320px','boxTitleHeight: 48px'],
        'ui/text/text_entity.cpp':['QDataStream::Qt_5_1','application/x-td-field-tags','QString JoinTag','bool IsSeparateTag'],
        'ui/text/text.cpp':['void ValidateQuotePaintCache','void FillQuotePaint','p.setCompositionMode(QPainter::CompositionMode_Source)'],
        'ui/style/style_core_font.cpp':['QFont::DemiBold','Cascadia Mono','Consolas'],
        'ui/widgets/menu/menu_action.cpp':['icon->paint(p, _st.itemIconPosition, width());','enabled ? _st.itemFg : _st.itemFgDisabled'],
    }.items():
        data=read(args.lib_ui_root,UI_PIN,path)
        assert all(needle in data.decode() for needle in needles),path
        styles.append(dict(path=path,repository='lib_ui',commit=UI_PIN,sha256=hashlib.sha256(data).hexdigest()))
    path='base/qthelp_url.cpp'
    data=read(args.lib_base_root or args.lib_ui_root.parent/'lib_base',BASE_PIN,path)
    assert all(needle in data.decode() for needle in ['QString validate_url','qstr("http://") + trimmed','qstr("tg")','qstr("tonsite")'])
    styles.append(dict(path=path,repository='lib_base',commit=BASE_PIN,sha256=hashlib.sha256(data).hexdigest()))
    def add(name,source,lib=False):
        data=read(args.lib_ui_root if lib else args.reference_root,UI_PIN if lib else PIN,source)
        payload[name]=data
        assets.append(dict(path=name,source=source,repository='lib_ui' if lib else 'tdesktop',commit=UI_PIN if lib else PIN,sha256=hashlib.sha256(data).hexdigest(),license='Apache-2.0' if lib and source.startswith('fonts/') else 'GPL-3.0-or-later'))
    mime_source='Telegram/SourceFiles/core/mime_type.cpp'
    mime_data=subprocess.check_output(['git','-C',str(args.reference_root),'show',PIN+':'+mime_source]);mime_text=mime_data.decode()
    types={}
    for name in ('Image','Video'):
        raw=mime_text.split('static const auto k'+name+' = SplitExtensions(',1)[1].split('"_q);',1)[0].split('u"',1)[1]
        values=raw.replace('\\',' ').split();assert values and all(re.fullmatch(r'[a-z0-9-]+',v) for v in values)
        types[name.lower()]=values
    data=(json.dumps(types,indent=2)+'\n').encode();payload['drag_types.json']=data
    assets.append(dict(path='drag_types.json',source=mime_source,repository='tdesktop',commit=PIN,sha256=hashlib.sha256(data).hexdigest(),source_sha256=hashlib.sha256(mime_data).hexdigest(),derivation='SplitExtensions kImage/kVideo verbatim token lists',license='GPL-3.0-or-later'))
    for source,name in [('chat/input_attach','input_attach'),('history_down_arrow','history_down_arrow'),('history_down_circle','history_down_circle'),('history_down_shadow','history_down_shadow')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/{source}{suffix}.png')
    for scale in (1,2,3):
        suffix='' if scale==1 else f'@{scale}x'
        add('emoji_search_input'+suffix+'.png','Telegram/Resources/icons/emoji/emoji_search_input'+suffix+'.png')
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
    for name,source in [('drag_files','local_storage/documents'),('drag_media','local_storage/photos'),('drag_archive','chat/large_zip')]:
        add(name+'.svg',f'Telegram/Resources/icons/{source}.svg')
    for name,source in [('composer_quote','chat/mini_quote'),('composer_copy','chat/mini_copy'),('composer_quote_expand','intro_country_dropdown')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/{source}{suffix}.png')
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
    for name,source in [('peer_qr_fee_star','premium/star'),('peer_qr_reset','chat/refresh'),('peer_qr_timer_off','menu/timer_off')]:
        add(name+'.svg',f'Telegram/Resources/icons/{source}.svg')
    for scale in (1,2,3):
        suffix='' if scale==1 else f'@{scale}x'
        add(f'qr_share_when_online{suffix}.png',f'Telegram/Resources/icons/menu/send_when_online{suffix}.png')
        add(f'qr_share_paid_star{suffix}.png',f'Telegram/Resources/icons/payments/premium_emoji{suffix}.png')
        add(f'media_menu_all{suffix}.png',f'Telegram/Resources/icons/menu/all_media{suffix}.png')
        add(f'story_next{suffix}.png',f'Telegram/Resources/icons/stories/next{suffix}.png')
        add(f'story_save{suffix}.png',f'Telegram/Resources/icons/menu/stories_save{suffix}.png')
    for name,source in [('story_recent','info/info_stories_recent'),('story_archive','info/info_stories_archive'),('story_viewed_date','menu/read_ticks_s'),('story_reposted_date','mediaview/mini_repost'),('story_forwarded_date','statistics/mini_stats_share')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/{source}{suffix}.png')
    for name,source in [('story_video_pause','player/player_pause'),('story_volume_off','player/player_volume_off'),('story_volume_small','player/player_volume_small'),('story_volume_on','player/player_volume_on'),('story_grid_video_play','overview_video_play'),('story_grid_hidden','chat/mini_gift_hidden'),('story_grid_pinned','dialogs/dialogs_pinned'),('story_grid_pinned_shadow','dialogs/dialogs_pinned_shadow'),('story_grid_check','overview_photo_check'),('story_album_add','settings/plus')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/{source}{suffix}.png')
    add('story_album_reorder.svg','Telegram/Resources/icons/menu/reorder.svg')
    for name,source in [('story_select_close','info/info_close'),('story_select_forward','info/info_media_forward'),('story_select_delete','info/info_media_delete'),('story_select_profile','info/info_stories_to_profile')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/{source}{suffix}.png')

    for name,source in [('play','player_play_big'),('pause','player_pause_big'),('fullscreen','player_fullscreen'),('fullscreen_out','player_minimize')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add('media_video_'+name+suffix+'.png',f'Telegram/Resources/icons/player/{source}{suffix}.png')
    for name,source in [('media_video_settings','player/player_settings'), *[('media_speed_'+value.replace('.','_'),'player/speed/audiospeed_menu_'+value) for value in ('0.5','1.0','1.2','1.5','1.7','2.0')]]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/{source}{suffix}.png')
    for name,source in [('media_video_pip','player_pip'),('media_pip_play','player_pip_play'),('media_pip_pause','player_pip_pause'),('media_pip_close','player_pip_close'),('media_pip_enlarge','player_pip_enlarge')]:
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add(name+suffix+'.png',f'Telegram/Resources/icons/player/{source}{suffix}.png')
    for name in ('left','top','top_left'):
        for scale in (1,2,3):
            suffix='' if scale==1 else f'@{scale}x'
            add('media_pip_shadow_'+name+suffix+'.png',f'icons/calls/call_shadow_{name}{suffix}.png',True)
    for name in ('Regular','Italic','SemiBold','SemiBoldItalic'):
        add(f'fonts/OpenSans-{name}.ttf',f'fonts/OpenSans-{name}.ttf',True)
    payload['manifest.json']=(json.dumps(dict(upstream_commit=PIN,lib_ui_commit=UI_PIN,style_consumers=styles,assets=assets),indent=2)+'\n').encode()
    payload['NOTICE.md']=(f'# Shared desktop controls\n\nOriginal Telegram Desktop resources at {PIN}; GPL-3.0-or-later.\n'
        f'Original Open Sans fonts from lib_ui {UI_PIN}; Apache-2.0.\n'
        'Masks and fonts are unchanged upstream bytes. The older reference resource archive is preserved separately.\n'
        'Peer QR fee star/reset/timer-off vectors retain original bytes; boxes.style consumes them at11px/24px, including each device pixel ratio.\n'
        'QR image sharing uses the unchanged menu/send_when_online masks at all three device pixel ratios, consumed by menuIconWhenOnline and the native ShareBox send menu.\n'
        'The paid-share label retains original payments/premium_emoji masks, consumed by starIconEmoji in ui/effects/credits.style and PaidSendButtonText; payment execution is not supplied by these resources.\n'
        'Media viewer Show All Photos uses the unchanged menu/all_media masks at1x/2x/3x, consumed by mediaMenuIconShowAll in ui/menu_icons.style.\n'
        'Video Story duration badges use unchanged overview_video_play masks at1x/2x/3x from overview.style.\n'
        'Story media headers use unchanged player_pause/player_volume_off/small/on masks at1x/2x/3x and reuse the existing player_play masks; geometry and controls come from media_stories_header.cpp and media_view.style.\n'
        'Picture-in-picture uses original player_pip/play/pause/close/enlarge masks at1x/2x/3x; original lib_ui callShadow masks retain GPL-3.0-or-later provenance,distinct from Apache OpenSans fonts.\n'
        'Media speed settings retain original player_settings andsix audiospeed_menu masks at1x/2x/3x; consumed by SettingsButton,FillSpeedMenu andmediaviewSpeedButton/menu,withsource speed bounds0.5..2.5.\n'
        'Ordinary media playback uses original player_play_big/player_pause_big/player_fullscreen/player_minimize masks at1x/2x/3x; PlaybackControls consumes them in media_view.style.\n'
        'Story albums/grid retain original mini_gift_hidden,dialogs_pinned/shadow,overview_photo_check,settings/plus masks and menu/reorder vector; consumed by credits.style,overview.style and menu_icons.style.\n'
        'Story selection bars use unchanged info_close/info_media_forward/info_media_delete/info_stories_to_profile masks at1x/2x/3x, consumed by infoTopBar and infoLayerTopBar style controls.\n'
        'Recent Stories uses unchanged info/info_stories_recent masks at1x/2x/3x, consumed by infoIconMediaStoriesRecent in info.style.\n'
        'Story Archive uses unchanged info/info_stories_archive masks at1x/2x/3x, consumed by infoIconMediaStoriesArchive in info.style.\n'
        'Story viewer rows use unchanged menu/read_ticks_s, mediaview/mini_repost and statistics/mini_stats_share masks at1x/2x/3x, consumed by whoReadDateChecks, whoRepostedDateHeart and whoForwardedDateHeart in ui/chat/chat.style.\n'
        f'See https://github.com/telegramdesktop/tdesktop/blob/{PIN}/LEGAL and the embedded Open Sans license records.\n').encode()
    if args.verify_only:
        assert {p.relative_to(TARGET).as_posix() for p in TARGET.rglob('*') if p.is_file()}==set(payload)
        for name,data in payload.items():assert (TARGET/name).read_bytes()==data,name
    else:
        for name,data in payload.items():
            file=TARGET/name;file.parent.mkdir(parents=True,exist_ok=True);file.write_bytes(data)
    print('Verified' if args.verify_only else 'Imported',len(assets),'current source control/font assets with separate provenance.')

if __name__=='__main__':main()
