# Shared desktop controls

Original Telegram Desktop resources at bf4f714036f21c750d535dab199c811b3f9bfdd4; GPL-3.0-or-later.
Original Open Sans fonts from lib_ui caaa3f1eb20bab7ef838c6aea35db2397e8f3f07; Apache-2.0.
Conference join confirmations retain the original calls/group_call_logo masks at all three scales; conference.json records their upstream paths and SHA-256 hashes.
Masks and fonts are unchanged upstream bytes. The older reference resource archive is preserved separately.
Peer QR fee star/reset/timer-off vectors retain original bytes; boxes.style consumes them at11px/24px, including each device pixel ratio.
QR image sharing uses the unchanged menu/send_when_online masks at all three device pixel ratios, consumed by menuIconWhenOnline and the native ShareBox send menu.
The paid-share label retains original payments/premium_emoji masks, consumed by starIconEmoji in ui/effects/credits.style and PaidSendButtonText; payment execution is not supplied by these resources.
Media viewer Show All Photos uses the unchanged menu/all_media masks at1x/2x/3x, consumed by mediaMenuIconShowAll in ui/menu_icons.style.
Video Story duration badges use unchanged overview_video_play masks at1x/2x/3x from overview.style.
Story media headers use unchanged player_pause/player_volume_off/small/on masks at1x/2x/3x and reuse the existing player_play masks; geometry and controls come from media_stories_header.cpp and media_view.style.
Picture-in-picture uses original player_pip/play/pause/close/enlarge masks at1x/2x/3x; original lib_ui callShadow masks retain GPL-3.0-or-later provenance,distinct from Apache OpenSans fonts.
Media speed settings retain original player_settings andsix audiospeed_menu masks at1x/2x/3x; consumed by SettingsButton,FillSpeedMenu andmediaviewSpeedButton/menu,withsource speed bounds0.5..2.5.
Ordinary media playback uses original player_play_big/player_pause_big/player_fullscreen/player_minimize masks at1x/2x/3x; PlaybackControls consumes them in media_view.style.
Story albums/grid retain original mini_gift_hidden,dialogs_pinned/shadow,overview_photo_check,settings/plus masks and menu/reorder vector; consumed by credits.style,overview.style and menu_icons.style.
Story selection bars use unchanged info_close/info_media_forward/info_media_delete/info_stories_to_profile masks at1x/2x/3x, consumed by infoTopBar and infoLayerTopBar style controls.
Recent Stories uses unchanged info/info_stories_recent masks at1x/2x/3x, consumed by infoIconMediaStoriesRecent in info.style.
Story Archive uses unchanged info/info_stories_archive masks at1x/2x/3x, consumed by infoIconMediaStoriesArchive in info.style.
Story viewer rows use unchanged menu/read_ticks_s, mediaview/mini_repost and statistics/mini_stats_share masks at1x/2x/3x, consumed by whoReadDateChecks, whoRepostedDateHeart and whoForwardedDateHeart in ui/chat/chat.style.
See https://github.com/telegramdesktop/tdesktop/blob/bf4f714036f21c750d535dab199c811b3f9bfdd4/LEGAL and the embedded Open Sans license records.

Chat-list and header menus retain original menu/add_to_folder and menu/silent PNG masks at1x/2x/3x from the same pinned Telegram source; chat_menus.json records exact upstream paths, byte sizes and SHA-256 hashes. These files are unchanged source bytes and use the existing controls resource prefix; the older native archive is preserved.

Archive drawer and contextual menus retain unchanged menu/archive_open, menu/move_to_menu, menu/move_from_menu and menu/faq PNG masks at1x/2x/3x. archive_menu.json records the pinned source bytes, consumers and the original 5000ms move explanation with364px preferred toast width. Other native and controls extension groups retain their separate provenance.
