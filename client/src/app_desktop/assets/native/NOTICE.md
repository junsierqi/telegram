# Native Telegram desktop resources

The PNG masks and decompressed wallpaper come from Telegram Desktop commit
`690d9209eebef6b2d4efc1778b2a100b9fa6d55f`, read from the local reference checkout.
Their original paths, scales, byte sizes and SHA-256 hashes are in `manifest.json`.
Telegram Desktop is Copyright (c) 2014-2026 The Telegram Desktop Authors and is
distributed under GPL-3.0-or-later. See `LICENSE-GPL-3.0.txt` and upstream
<https://github.com/telegramdesktop/tdesktop/blob/690d9209eebef6b2d4efc1778b2a100b9fa6d55f/LEGAL>.
The wallpaper SVG is only gzip-decompressed from `Telegram/Resources/art/background.tgv`;
its geometry has not been redrawn or simplified.

## Fonts

The four Open Sans TTF files are byte-for-byte copies from the `lib_ui` submodule
commit pinned by that Telegram checkout:
`2485c73fa0d5bd387a218461467d048ba7203f6a`.
Source: <https://github.com/desktop-app/lib_ui/tree/2485c73fa0d5bd387a218461467d048ba7203f6a/fonts>.

The font's embedded name table states: Digitized data copyright © 2010-2011,
Google Corporation. Vendor: Ascender Corporation. Licensed under the Apache
License, Version 2.0. The four fonts retain their embedded notices and naming.
See `LICENSE-APACHE-2.0.txt` and <https://www.apache.org/licenses/LICENSE-2.0>.
These fonts must not be relabeled as newly authored project assets.

## Gradient adaptation

The default light gradient arithmetic in `desktop_assets.cpp` is adapted from
Desktop App Toolkit, Copyright (c) 2014-2026 The Desktop App Toolkit Authors,
GPL-3.0-or-later:
<https://github.com/desktop-app/lib_ui/blob/2485c73fa0d5bd387a218461467d048ba7203f6a/ui/image/image_prepare.cpp>.
Toolkit legal notice: <https://github.com/desktop-app/legal/blob/master/LEGAL>.
The implementation retains the default rotation 0 / progress 1 four-color swirl,
64×64 field, smooth 512×512 enlargement and neighboring-pixel dither. A fixed
dither seed makes local captures repeatable; upstream uses random bytes, so exact
noise pixels are deliberately not claimed. Other animated phases are not ported.

Pattern layout/composition follows `ui/chat/chat_theme.cpp` in the pinned Telegram
source: fit the tall pattern to the full viewport height, repeat an odd number of
columns centered horizontally, and blend at 50% opacity using SoftLight. The
gradient colors come from `data/data_wall_paper.cpp::WallPaper::ConstructDefault`.

The Classic scheme uses the native patterned gradient. Day, Tinted and Night use
the original solid wallpapers from their pinned embedded theme archives, as
documented below. User-imported themes are outside this mapping.

## Integration and limits

Embed this directory with Qt resource prefix `/native` and this directory as BASE;
include the JSON files as well as `fonts/`, `icons/` and `wallpaper/` files.
Call `desktop_assets::register_native_fonts()` after QApplication construction.
Use Open Sans at logical pixel sizes; native semibold is QFont::DemiBold (600).
Icon keys are mapped in `icon-map.json`. The PNGs encode coverage as grayscale
(white ink on black); the PNG container alpha is not the icon's coverage mask.
The runtime converts grayscale to alpha before tinting. Source ink retains its
logical size inside the requested canvas; transparent source padding may be
clipped rather than shrinking the icon. Active and selected modes preserve the supplied
tint, while disabled mode reduces alpha to 45%. Hover colors are selected by the
calling widget, rather than inferred from unrelated global palette settings.
Unknown icon keys return a null QIcon so integration can choose an explicit fallback.

## QR encoder

`qrcodegen/qrcodegen.hpp` and `qrcodegen/qrcodegen.cpp` are unchanged Project Nayuki
QR Code generator C++ sources, MIT licensed, release `v1.8.0`, pinned commit
`720f62bddb7226106071d4728c292cb1df519ceb` (the release tag object is
`7ad95cedd8464a87f82221283612732ae4f3f305`).
See <https://github.com/nayuki/QR-Code-generator/tree/720f62bddb7226106071d4728c292cb1df519ceb/cpp>,
`qrcodegen/LICENSE-MIT.txt` and `qrcodegen/provenance.json`.
No local encoder source was available; the reference checkout's `Telegram/lib_qr`
submodule was empty and has not been initialized or modified.
The unchanged implementation lives in `third_party/qrcodegen` and is compiled once
by the Qt-free `client_qrcode` CMake target. Qt rendering uses exact UTF-8 data with ECI, medium error correction,
an integer physical pixel scale and at least a four-module quiet zone. Payloads
come from the caller's own application URL; this does not provide Telegram login
tokens or make any network request.

## Offline countries and calling codes

`countries.inc` is a derived, unlocalized projection of all 231 entries in
`Telegram/SourceFiles/countries/countries_instance.cpp`, `FallbackList`, lines 18?250,
from Telegram Desktop commit `690d9209eebef6b2d4efc1778b2a100b9fa6d55f`.
Local source SHA-256: `66beeadad4427e3e6ced0d824f2bc16574e0eff234d95ddecc909e2f5183dea0`.
Only the original name, ISO2 and the first CallingCodeInfo calling_code are retained;
source ordering, names and digits are unchanged. Prefix hints and phone formatting
patterns are not country calling codes and are intentionally outside this picker API.
This is checked-in offline fallback data, not a live country-list service.
Copyright (c) 2014-2026 The Telegram Desktop Authors, GPL-3.0-or-later.
See the bundled `LICENSE-GPL-3.0.txt` and the pinned upstream LEGAL link above.

## Settings main icon corrections

`settings_advanced` and `settings_scale` reuse exact `menu/manage` and
`menu/show_in_chat` PNG masks at 1/2/3x from the pinned Telegram checkout.
The main builder selects menuIconManage; SetupInterfaceScale selects
menuIconShowInChat; Speakers and Camera can use the existing `unmute` key.
`settings_premium` and `settings_stars` retain the original filled, sliced
`settings/star.svg` geometry (also copied unchanged) and apply the static
ColorizedSvg transformation from ui/effects/premium_graphics.cpp417-440.
Premium uses ButtonGradientStops: #55a5ff at0, #a767ff at0.6, #db5c9d at1.
Credits uses CreditsIconGradientStops: #ffb222 at0, #ffd951 at1. Colors come
from the exact lib_ui commit's ui/colors.palette, whose hash is recorded
in each derived asset. Native rendering uses Open Sans13 font ascent as
the square logical size, as AddPremiumStar does; caller tint is ignored.
These static icons do not implement the ColoredMiniStars particle animation.
All copied and derived Settings assets remain GPL-3.0-or-later.

## Four local embedded chat themes

`themes/theme-map.json` records the four original EmbeddedThemes() schemes
from window/themes/window_themes_embedded.cpp232-282: Classic has an empty
upstream theme path; Day is day-blue.tdesktop-theme; Tinted is
night.tdesktop-theme; Night is night-green.tdesktop-theme. The custom-base
ZIP files are not this four-card mapping and are not substituted.
The three local ZIPs are read without modification; each colors.tdesktop-theme
and background.png member is extracted byte-for-byte with source ZIP/member
SHA-256 recorded in manifest.json. Their1x1 PNGs are intentional solid-color
wallpapers, not missing pattern assets. Classic reuses the original default
lib_ui colors.palette and the already-bundled native four-color/pattern painter.
The default palette is reused from the previously verified pinned local cache;
no network request was made for this addition. JSON resolves only unambiguous
hex/simple-alias colors; toolkit pipe-fallback expressions and dependent keys
are explicitly omitted rather than guessed. Raw original palettes are complete.
Source preview card colors are separate from actual chat wallpaper colors.
All palettes, wallpaper members and derived mapping remain GPL-3.0-or-later.

## Drawer and intro corrections

The menu/name_show and menu/phone masks and intro_qr_plane masks at 1/2/3x
are unchanged bytes from the pinned Telegram tree. The drawer_wallet.svg is a
local reconstruction from reference screenshot 12 because the pinned tree does
not contain that wallet icon; its manifest status is recreated, not source reuse.

The preview intro QR renderer uses the shared MIT encoder with quartile error
correction and version 6 (41 modules), an integer module size, and the native
44px blue circle with the 35px plane. Its surrounding 204px white label supplies
the quiet zone. The encoded URI is local preview data, not an official login token.

## Accent palette adaptation

The HSV color transformation in design_tokens.h is adapted from the pinned
lib_ui ui/style/style_palette_colorizer.cpp (Desktop App Toolkit Authors,
GPL-3.0-or-later). The hue threshold, per-scheme base accent and HSL lightness
limits come from Telegram window_themes_embedded.cpp::ColorizerFrom.
The nine default choices and custom multi-dot control follow settings_chat.cpp.
The custom editor follows the pinned Telegram ui/widgets/color_editor.cpp and
boxes.style geometry:390px width,256px hue/saturation field,19px lightness
strip,70px sample/value column, HSL/RGB/hex inputs and per-scheme lightness
limits. Pointer/keyboard changes remain local until Save. Palette rounding,
small-window adaptation and marker rendering are local Qt adaptations; native
shadow/slider arrow assets are not copied. The mapped local palette covers
this client's existing theme roles, not every upstream palette key, contrast
substitution or image recoloring.

## Userpic and toggle drawing adaptations

Default userpics use the vertical gradients and (size*13)/33 semibold sizing
from Telegram ui/empty_userpic.cpp and lib_ui historyPeer1..8UserpicBg/Bg2.
Local string IDs use a deterministic local color index. The34x20 toggle follows
lib_ui ui/widgets/checkbox.cpp::ToggleView (16px circle,2px border,14px travel,
1px shift); the surrounding row selects theme colors. Both source projects are
Copyright (c)2014-2026 their respective authors, GPL-3.0-or-later, at the pins
recorded above. These are code drawing adaptations, not newly licensed bitmap assets.

## Radius8 box shadows

Fifteen icons/round_shadow_box_{left,top,bottom,top_left,bottom_left} PNG masks
at1/2/3x are unchanged bytes from the pinned lib_ui commit above. Their Git
blob SHA-1s were checked against the commit tree as well as SHA-256/size in
manifest.json. The child NativeModalShadow layer follows ui/widgets/shadow.cpp
ShadowPaint and ui/widgets/widgets.style roundShadowRadius8px:10px extension,
23px corners, mirrored right pieces and stretched1px strips. White grayscale
coverage becomes alpha with the native black windowShadowFg. Source code and
masks are Desktop App Toolkit Authors, GPL-3.0-or-later. This layer is parented
to the existing client-area modal host and does not create a native window.

## Verified badge layers

Twelve profile_verified_{star,check} and dialogs/dialogs_verified_{star,check}
PNG masks at1/2/3x are unchanged bytes from the pinned Telegram commit.
The two-layer colors come from profileVerifiedCheckBg/Fg and
dialogsVerifiedIconBg/Fg with normal/hover/selected variants. The title/list
components reserve native badge width and preserve literal peer names. Only the
explicit isolated Telegram sample is marked verified; service kind and display
name do not mark normal provider accounts as verified. Normal verified-peer
metadata remains an unconnected backend capability. All masks are GPL-3.0-or-later.

Contacts sorting uses the pinned Telegram contacts_alphabet/contacts_online masks;
search uses the pinned lib_ui box_search masks. All nine1x/2x/3x originals are
listed in manifest.json with immutable source provenance and SHA256.

Connecting capsule/shadow masks are exact pinned Telegram originals at1x/2x/3x.
The local20px radial follows pinned lib_ui InfiniteRadialAnimation timing and
arc bounds; it uses the active native menu ink and opens existing proxy settings.

The6x10 bubble_tail mask and its2x/3x originals are reused from the pinned
Telegram tree. Local grouping/corner selection follows history_view_element.cpp
and history_view_message.cpp. Peer gradient/name colors use pinned native palettes.

Chat delivery state masks (history_sent/history_received and dialogs sending/sent/received, all three DPRs) retain the pinned Telegram Desktop source and license listed in manifest.json. Icon aliases share physical files; the manifest lists each physical path once.


## Compose preview strip and Saved Messages

Six chat/input_reply_settings and chat/input_edit masks at1/2/3x are unchanged bytes from Telegram Desktop690d9209eebef6b2d4efc1778b2a100b9fa6d55f. Three box_button_close masks are unchanged Desktop App Toolkit lib_ui2485c73fa0d5bd387a218461467d048ba7203f6a bytes. Git blob SHA1s were checked against both pinned trees; SHA256 and size are recorded in manifest.json. These assets and the adapted49px compose preview geometry are GPL-3.0-or-later, respective project authors. Saved Messages bookmark/gradient drawing follows pinned Telegram ui/empty_userpic.cpp; it creates no additional bitmap asset.

## Emoji atlas and catalogue

Original Telegram Desktop v7.4.4 bf4f714036f21c750d535dab199c811b3f9bfdd4 emoji atlas and category masks.
The eight WebP atlas sheets are losslessly re-encoded as PNG for the Qt build without
a WebP plugin; decoded RGBA hashes and original hashes are retained in emoji/provenance.json.
The 72px cells,32columns and original generator indices are unchanged.
Catalogue data is the exact export of pinned desktop-app/codegen dbd1d53137cd581cfdbeebe93bcaf54abf55ec74
PrepareData,ReadData and compatibility data functions, using lib_ui caaa3f1eb20bab7ef838c6aea35db2397e8f3f07 emoji.txt.
The build-only exporter in scripts/native_emoji_catalog compiles these original sources
and the standalone original lib_base QStringView header without source rewrites.
Source notices and upstream resource licensing remain with their original authors;
this project does not claim authorship of the emoji artwork or Unicode metadata.

## Power Usage controls

Twelve original1x/2x/3x coverage masks (menu/stickers, menu/emoji, menu/start_stream and info/edit/expand_arrow_small) are copied byte-for-byte from the same pinned Telegram Desktop checkout. Original resource authorship and licensing remain unchanged.

## Contact birthday icon

The original settings/birthday_add.svg is copied byte-for-byte from pinned Telegram Desktop and rendered at the source requested22px logical size. Original authorship and resource licensing are unchanged.

## Contact action animation atlases

Original photo_suggest_icon.tgs and camera_outline.tgs are preserved byte-for-byte.
Frames0..21 are rendered at original44px logical canvas and1x/2x/3x using the exact
Telegram-pinned desktop-app/rlottie 8c69fc20cf2e150db304311f1233a4b55a8892d7. The build-only renderer is not shipped.
The six PNG atlases preserve original artwork and alpha; no AI artwork or substitute icons are used.
Original Telegram resource authorship/licensing remains unchanged. Renderer source is LGPL-2.1-or-later;
it is obtained separately for reproducibility. Copy tools/desktop_assets/native_contact into a temporary root, clone the pinned
renderer as its source subdirectory, configure with installed Qt6, and build native_contact_frames.
Import with scripts/import_desktop_native_contact_icons.py; provenance records source/recipe/RGBA hashes.

## Photo editor control masks

Original32px rotate, flip, paint and undo PNGs are copied from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
at1x/2x/3x without changing their bytes or dimensions. Horizontal rotate/redo variants
follow codegen bed44322dcf4a8e3047873a9d0085f5a968f3dfa codegen/style/parsed_file.cpp:
`image.mirrored(true, false)`. Their RGBA pixel hashes and original source hashes
are recorded in manifest.json. No icon is redrawn or AI-generated.

## Photo drawing tool animations

Five original photo_editor TGS resources from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f are preserved unchanged.
All30 frames are rendered with desktop-app/rlottie 8c69fc20cf2e150db304311f1233a4b55a8892d7, at native20px and1x/2x/3x.
Original RGBA artwork is preserved. No artwork is redrawn. Source licensing remains unchanged.
The LGPL-2.1-or-later renderer is obtained separately and used only at build time.
Copy tools/desktop_assets/native_photo_editor to a temporary directory, configure RLOTTIE_SOURCE_DIR to the pinned
clean source and CMAKE_PREFIX_PATH to Qt6, and build native_photo_frames.
Run scripts/import_desktop_native_photo_tools.py; provenance includes every frame RGBA hash.

## Photo text style icons

Three original menu text_style SVGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte. ui/menu_icons.style requests22x22 rendering and0,2 menu offset.

## Checkbox control masks

Original lib_ui 2485c73fa0d5bd387a218461467d048ba7203f6a default_checkbox_check PNGs at1x/2x/3x
are copied byte-for-byte. widgets.style places the14x10 mask at4,7 on22px canvas.
Run scripts/import_desktop_native_check_controls.py with a clone containing the pinned commit.
No renderer, tracing or image resampling is involved. Upstream GPL-3.0-or-later licensing is unchanged.

## Settings connection masks

Original menu/network PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x on24px logical canvas, matching menuIconNetwork.
Run scripts/import_desktop_native_settings_icons.py with the pinned reference checkout.

## Sidebar suggestion close masks

Original dialogs/dialogs_cancel_search PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x on18px logical canvas.

## Settings back masks

Original info/info_back PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x on32px logical canvas.

## Account information masks

Original menu/payment_email and settings/photo PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x on24px logical canvas.

## Username list masks

Original info/edit/links_link and stickers_reorder PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x on32px/20px logical canvases.

## Account color masks

Original menu/colors PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x on24px logical canvas, matching menuIconChangeColors.

## Color pattern masks

Original settings/premium/features/feature_color_names PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x on24px logical canvas, matching menuBlueIconColorNames.

## Intro back masks

Original lib_ui 2485c73fa0d5bd387a218461467d048ba7203f6a box_button_back PNGs at1x/2x/3x are copied byte-for-byte.
introBackButton uses the16px mask centered in a56px control with a40px ripple area.

## Call history and picker masks

Original call arrows, group_manage_links and info_media_video PNG masks from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x, retaining16px/24px/32px logical canvases.
No redraw, resampling or license changes. Run scripts/import_desktop_native_calls.py with the pinned checkout.

## Call panel control masks

Original calls_present and mini_calls_arrow PNG masks from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x with24px/16px canvases. No redraw or resampling.
Run scripts/import_desktop_native_call_panel.py with the pinned checkout.

## Favorite reaction selection mask

Original player_check PNG mask from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
is preserved byte-for-byte at1x/2x/3x with its24px canvas. No redraw or resampling.
Run scripts/import_desktop_native_reaction_settings.py with the pinned checkout.

## Notification controls and preview artwork

Original dock_bounce, calls_receive, group_reactions and monitor PNG masks from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x, including the300x229 monitor canvas. The original126x126 Dino SVG
retains all vector colors and paths and renders at source36px size. No redraw or image resampling.
Run scripts/import_desktop_native_notifications.py with the pinned checkout.

## Small close masks

Original lib_ui 2485c73fa0d5bd387a218461467d048ba7203f6a simple_close PNGs at1x/2x/3x retain their10px canvas and original bytes. Used by the native notification sample close glyph.

## Notification sample logo

Original Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f art/logo_256_no_margin.png (256x256) is preserved byte-for-byte for the notification sample and anonymous preview avatar.

## Notification mute menu masks

Original Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f menu/mute_for, mute_for_plain, sound_select and sound_disable PNGs retain their24px canvas at1x/2x/3x and original bytes.

## Ringtone upload add masks

Original Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f settings/add PNGs retain their20px canvas at1x/2x/3x and original bytes. settings_common.cpp paints them on a20px round windowBgActive background.

## Document download masks

Original history_file_download PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f retain their32px canvas and original bytes at1x/2x/3x.
ui/chat/chat.style historyFileInDownload and historyFileOutDownload use this mask; the document control paints it centered in its44px circle.

## Notification action fade

Original lib_ui 2485c73fa0d5bd387a218461467d048ba7203f6a fade_horizontal PNGs retain their40x1 canvas at1x/2x/3x and original bytes. Used by window.style notifyFadeRight with the existing mask decoder and vertical fill.

## Notification title type masks

Original Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f dialogs/dialogs_chat (16x10) and dialogs/dialogs_channel (12x11) retain their non-square canvases and original bytes at1x/2x/3x. dialogs.style applies1,4 /3,4 offsets and3px skip in notification titles.

## Popup submenu arrow

Original Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f menu/submenu_arrow PNGs retain their24px canvas and bytes at1x/2x/3x. lib_ui2485c73fa0d5bd387a218461467d048ba7203f6a widgets.style defaultMenuArrow paints this full canvas, right6px and vertically centered.

## Peer header menu masks

Original export/clear/manage/report/boosts PNGs and original share_off.svg from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f are preserved at1x/2x/3x; window_peer_menu.cpp fillHistoryActions and menu_icons.style.

## Peer checklist mask

Original Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f menu/select PNGs retain24px canvas and original bytes at1x/2x/3x; menuIconCreateTodoList and PeerData::canCreateTodoLists.

## Global history timer artwork

Original ttl.tgs and autodelete_on/off masks from the pinned Telegram Desktop resource bundle. All180 animation frames rendered at100px and1x/2x/3x with the pinned desktop-app/rlottie renderer; original RGBA and alpha preserved. Source animation, renderer/recipe hashes and pixel hashes are recorded in ttl/provenance.json. Renderer tools are build-only; original Telegram resource licensing remains unchanged.

## Report details artwork

Original blocked_peers_empty.tgs and settings/premium/arrow masks from the pinned Telegram Desktop resource bundle. All180 animation frames rendered at120px and1x/2x/3x with the pinned desktop-app/rlottie renderer; original RGBA and alpha preserved. Source animation, renderer/recipe hashes and pixel hashes are recorded in report/provenance.json. Renderer tools are build-only; original Telegram resource licensing remains unchanged.

## Sharing controls artwork

Original stop.tgs and menu/share_on.svg/menu/download_off.svg masks from the pinned Telegram Desktop resource bundle. All90 animation frames rendered at120px and1x/2x/3x with the pinned desktop-app/rlottie renderer; original RGBA and alpha preserved. Source animation, renderer/recipe hashes and pixel hashes are recorded in sharing/provenance.json. Renderer tools are build-only; original Telegram resource licensing remains unchanged.

## Invite link button masks

Original32px info/edit/links_copy,links_share,links_reactivate,links_delete,dotsmini,roundbtn_plus PNGs from Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f
are preserved byte-for-byte at1x/2x/3x,including original transparent canvas.

## Boost feature masks

Original Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f limits/boost and premium feature PNGs retain24px canvases and original bytes at1x/2x/3x; ui/boxes/boost_box.cpp and ui/effects/premium.style.

## Photo viewer masks

Original Telegram Desktop 690d9209eebef6b2d4efc1778b2a100b9fa6d55f media/view/media_view.style navigation and Windows title masks retain their24px and44x32px canvases and complete PNG bytes at1x/2x/3x, including original shadow layers. See upstream GPL license above.

## Notification artwork source refresh

The notification resource group is now pinned to Telegram Desktop v7.4.4 (bf4f714036f21c750d535dab199c811b3f9bfdd4).
The original Dino SVG removes the former SVG mask, allowing Qt 6.11.3 to render the vector paths sharply at high DPI.
The other 37 notification masks and anonymous-logo resource retain identical bytes. The 126px viewBox and 36px display size are unchanged.
Per-resource manifest entries identify this source; unrelated resource groups retain their existing provenance.


## Physical source and build-tool locations

The logical source-catalog identifiers above remain stable for reproduction.
The QR source, MIT license and provenance are in `third_party/qrcodegen`;
the QtCore country initializer is in `client/src/countries/countries.inc`.
Artwork exporters and their unchanged recipes are in `tools/desktop_assets`.
`scripts/desktop_asset_paths.py` resolves the old catalog names to these physical
locations. Catalog counts include source/support inputs; they do not describe
the runtime resource count. Source code and exporter recipes are not embedded
as artwork. The QR MIT license and provenance retain their original resource
aliases, while image/font/animation bytes and aliases remain unchanged.

## Pinned history button

`icons/pinned_show_all.png`, `icons/pinned_show_all@2x.png` and
`icons/pinned_show_all@3x.png` are exact Telegram Desktop 7.4.4 bytes from
commit `bf4f714036f21c750d535dab199c811b3f9bfdd4`, `Telegram/Resources/icons/`,
under the existing Telegram Desktop GPL-3.0-or-later license. Per-file source URLs,
SHA-256 hashes and byte counts are recorded in `manifest.json`. This import does
not change the base revision of the existing resource catalog.
