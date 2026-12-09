#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QStringView>
#include <QVector>
#include <array>
#include <vector>

class QPainter;

// GUI-thread helpers. Resources are embedded with prefix /native and BASE
// assets/native; see assets/native/manifest.json for pinned upstream sources.
namespace desktop_assets {

// Original20px one-shot toast samples,GUI-thread only. Frame0..59,DPR(0,8].
QImage native_story_toast_frame(bool pin,int frame,qreal device_pixel_ratio=1.);

struct CountryChoice {
    QString name;
    QString iso2;
    QString calling_code; // Digits only, without a leading plus.
};

// All 231 entries from the pinned official offline fallback, in source order.
// Uses each entry's first CallingCodeInfo; no network, localization or inference.
const QVector<CountryChoice>& native_countries();
// Pinned offline tail groups; shared-code prefixes use entered tail digits.
QVector<int> native_phone_groups(const QString& calling_code,const QString& tail_digits={});

struct FontRegistration {
    bool regular = false;
    bool italic = false;
    bool semibold = false;
    bool semibold_italic = false;
    QString family;
    bool complete() const { return regular && italic && semibold && semibold_italic; }
};

// Call after QApplication construction, before constructing application widgets.
FontRegistration register_native_fonts();

// 'side' is the logical canvas size. Source masks retain their native logical
// dimensions, centered in that canvas, and only shrink when the canvas is smaller.
// Normal/Active/Selected use the supplied tint; Disabled uses the same tint at 45%.
// settings_premium/settings_stars preserve the official gradient and use normal13
// font ascent as their ink canvas; caller tint does not override these two keys.
// Unknown keys return a null icon, so integration can explicitly choose a fallback.
QIcon native_icon(const QString& key, int side = 24, const QColor& color = QColor("#707579"));
// Original PNG coverage, tinted at its complete source canvas (also non-square).
QImage native_mask_image(const QString& key,int scale,const QColor& color);
// Decode opaque grayscale coverage as well as container alpha before tinting.
QImage native_grayscale_mask(const QImage& encoded,const QColor& color);
QIcon application_grayscale_icon(const QString& resourceBase,const QColor& color);
QStringList native_icon_keys();

// Original contact action frames0..21. Preserve the full44px canvas at each
// DPR (including transparent padding); invalid names/frames return null.
QIcon native_contact_action_icon(const QString& name, int frame, const QColor& color);
// Original30-frame photo tool artwork,20px at1x/2x/3x; RGBA is not tinted.
QIcon native_photo_tool_icon(const QString& name, int frame);
// Original100px TTL illustration,180frames at60fps; RGBA stays unchanged.
QPixmap native_ttl_frame(int frame,qreal device_pixel_ratio=1.);
QPixmap native_report_frame(int frame,qreal device_pixel_ratio=1.);
QPixmap native_peer_qr_empty_frame(int frame,qreal device_pixel_ratio=1.);
QPixmap native_sharing_frame(int frame,qreal device_pixel_ratio=1.);

// Pinned original generator catalogue and72px atlas cells; GUI thread only.
int native_emoji_count();
// Original generator's longest alias match, including optional VS16 units.
// Returns consumed UTF-16 units; bare copyright/registered/trademark stay text.
int native_emoji_length(QStringView text);
QStringList native_emoji_category(int category);
QStringList native_emoji_variants(const QString& token);
QPixmap native_emoji_pixmap(const QString& token,int side=24,qreal device_pixel_ratio=0.);

// Real QR Model 2 encoding of the exact UTF-8 text (including Unicode via ECI).
// Four-module quiet zone; integer physical pixels per module, no smoothing.
// DPR=0 selects the primary screen's DPR; pass a widget's DPR for its screen.
// Returns a null pixmap for empty/oversized input or insufficient render size.
// Native PeerQr 248px alpha mask, rounded modules and original center plane.
// Scale1..8 is an integer physical output multiplier; no internal quiet zone.
QImage native_peer_qr_mask(const QString& text,int scale=1);
struct NativePeerQrMatrix {int size=0;std::vector<bool> values;};
// Peer QR Encode follows original lib_qr's UTF-8 encodeText (no extra ECI segment).
// Empty/oversized/NUL-containing input returns an empty matrix.
NativePeerQrMatrix native_peer_qr_matrix(const QString& text);
// PeerQrSurface's plain ink image: source rounded modules, oversample2/smooth scale.
// The card renderer owns the center disk/white plane. DPR1..8, physical side<=4096.
QImage native_peer_qr_image(const QString& text,int side,const QColor& ink,int scale=1);
QImage native_qr_gradient(const QSize& target,const std::array<QColor,4>& colors,int half_degree_step=0);

QPixmap qr_pixmap(const QString& text, int side = 240,
                 const QColor& foreground = Qt::black, const QColor& background = Qt::white,
                 qreal device_pixel_ratio = 0.);

// Full viewport anchors the pattern and gradient; dirty_rect only restricts paint.
// Light: official four-color gradient, source pattern layout and SoftLight blend.
// Dark: caller's palette background with the native pattern at subtle contrast;
// this does not claim reproduction of a particular imported Telegram night theme.
void paint_native_wallpaper(QPainter& painter, const QRect& full_viewport,
                            const QRect& dirty_rect, bool dark, const QColor& base_bg, int phase=0);

// Service-neutral input for the desktop badge; marked-only chats contribute one.
struct UnreadBadgeItem {
    quint64 unread=0;
    qint64 mutedUntilMs=0;
    bool marked=false;
    long long mentions=0;
    long long pinned_mentions=0;
};
struct UnreadBadgeState { quint64 count=0; bool muted=false; };
UnreadBadgeState unread_badge_state(const QVector<UnreadBadgeItem>& items,bool includeMuted,bool countMessages,qint64 nowMs);
UnreadBadgeState unread_with_mentions_badge_state(const QVector<UnreadBadgeItem>& items,
    bool include_muted, bool count_messages, bool notify_pinned, qint64 now_ms);
// Main-menu counters use the pinned source's decimal K/M/B display thresholds.
QString short_unread_count(quint64 count);
// Windows native tray behavior: monochrome dot; colored small counter.
QImage with_tray_unread(QImage image,quint64 count,bool muted,bool monochrome,
    QColor activeColor=QColor("#f23c34"),QColor mutedColor=QColor("#888888"),QColor textColor=Qt::white);

} // namespace desktop_assets
