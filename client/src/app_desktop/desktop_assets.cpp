// Native resources: Telegram Desktop, GPL-3.0-or-later.
// Gradient arithmetic adapted from Desktop App Toolkit's image_prepare.cpp,
// Copyright (c) 2014-2026 The Desktop App Toolkit Authors, GPL-3.0-or-later.
// Pinned sources, license texts and adaptation details: assets/native/NOTICE.md.
#include "desktop_assets.h"
#include "chat/message_mentions.h"
#include "app_desktop/desktop_icon_mask.h"

#include <QCache>
#include <QDebug>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QScreen>
#include <QSvgRenderer>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <limits>

// Pinned upstream MIT encoder is linked through its Qt-free library target.
#include "qrcodegen.hpp"

namespace desktop_assets {
namespace {

struct NativeEmojiTrieNode {QHash<ushort,int> next;int index=-1;bool postfixRequired=false;};
struct NativeEmojiRegistry {
    QStringList texts; QVector<bool> variated,colored; QVector<QVector<int>> categories; QHash<QString,int> aliases;
    QVector<NativeEmojiTrieNode> trie{{}};
};
const NativeEmojiRegistry& emoji_registry() {
    static const auto result=[] {
        NativeEmojiRegistry data; QFile file(":/native/emoji/catalog.json"); if(!file.open(QIODevice::ReadOnly)) return data;
        const auto root=QJsonDocument::fromJson(file.readAll()).object(); const auto items=root.value("items").toArray();
        if(items.size()!=3900) return data;
        for(const auto& value:items) { const auto item=value.toObject(); if(item.value("index").toInt()!=data.texts.size()) return NativeEmojiRegistry{}; data.texts.push_back(item.value("text").toString()); data.variated.push_back(item.value("variated").toBool()); data.colored.push_back(item.value("colored").toBool()); }
        for(const auto& value:root.value("categories").toArray()) { QVector<int> category; for(const auto& index:value.toArray()) { const auto n=index.toInt(-1); if(n<0 || n>=data.texts.size()) return NativeEmojiRegistry{}; category.push_back(n); } data.categories.push_back(category); }
        for(const auto& value:root.value("aliases").toArray()) { const auto alias=value.toArray(); if(alias.size()!=2) return NativeEmojiRegistry{}; const auto index=alias[1].toInt(-1); if(index<0 || index>=data.texts.size()) return NativeEmojiRegistry{}; data.aliases.insert(alias[0].toString(),index); }
        // codegen/emoji/generator.cpp writeFindFromDictionary consumes one
        // optional FE0F after each UTF-16 unit. The three required selectors
        // come from the pinned codegen/emoji/data.cpp PostfixRequired table.
        const std::array<int,3> required={data.aliases.value(QString(QChar(0x2122)),-1),data.aliases.value(QString(QChar(0x00a9)),-1),data.aliases.value(QString(QChar(0x00ae)),-1)};
        for(auto it=data.aliases.cbegin();it!=data.aliases.cend();++it) {
            int node=0;
            for(const auto ch:it.key()) {
                int next=data.trie[node].next.value(ch.unicode(),-1);
                if(next<0) {next=data.trie.size();data.trie[node].next.insert(ch.unicode(),next);data.trie.push_back({});}
                node=next;
            }
            data.trie[node].index=it.value();data.trie[node].postfixRequired=std::find(required.begin(),required.end(),it.value())!=required.end();
        }
        return data;
    }();
    return result;
}
int emoji_index(QString token) { token.remove(QChar(0xfe0f)); return emoji_registry().aliases.value(token,-1); }

const QHash<QString, QString>& icon_paths() {
    static const auto paths = [] {
        QHash<QString, QString> result;
        QFile file(QStringLiteral(":/native/icon-map.json"));
        if (!file.open(QIODevice::ReadOnly)) return result;
        const auto object = QJsonDocument::fromJson(file.readAll()).object();
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (it.value().isString()) result.insert(it.key(), it.value().toString());
        }
        return result;
    }();
    return paths;
}

QString icon_resource_base(const QString& key) {
    if (key == QLatin1String("archive_open")) return QStringLiteral(":/controls/menu_archive_open");
    if (key == QLatin1String("archive_move_to_menu")) return QStringLiteral(":/controls/menu_move_to_menu");
    if (key == QLatin1String("archive_move_from_menu")) return QStringLiteral(":/controls/menu_move_from_menu");
    if (key == QLatin1String("archive_help")) return QStringLiteral(":/controls/menu_faq");
    if (key == QLatin1String("add_to_folder")) return QStringLiteral(":/controls/menu_add_to_folder");
    if (key == QLatin1String("silent")) return QStringLiteral(":/controls/menu_silent");
    if (key == QLatin1String("music")) return QStringLiteral(":/application/shared_media/music");
    if (key == QLatin1String("gifs")) return QStringLiteral(":/application/shared_media/gifs");
    if(key==QLatin1String("story_video_pause")) return QStringLiteral(":/controls/story_video_pause");
    if(key==QLatin1String("story_volume_off")) return QStringLiteral(":/controls/story_volume_off");
    if(key==QLatin1String("story_volume_small")) return QStringLiteral(":/controls/story_volume_small");
    if(key==QLatin1String("story_volume_on")) return QStringLiteral(":/controls/story_volume_on");
    if(key==QLatin1String("story_grid_video_play")) return QStringLiteral(":/controls/story_grid_video_play");
    if(key==QLatin1String("story_select_close")) return QStringLiteral(":/controls/story_select_close");
    if(key==QLatin1String("story_select_forward")) return QStringLiteral(":/controls/story_select_forward");
    if(key==QLatin1String("story_select_delete")) return QStringLiteral(":/controls/story_select_delete");
    if(key==QLatin1String("story_select_profile")) return QStringLiteral(":/controls/story_select_profile");
    if(key==QLatin1String("story_save")) return QStringLiteral(":/controls/story_save");
    if(key==QLatin1String("story_grid_hidden")) return QStringLiteral(":/controls/story_grid_hidden");
    if(key==QLatin1String("story_grid_pinned")) return QStringLiteral(":/controls/story_grid_pinned");
    if(key==QLatin1String("story_grid_pinned_shadow")) return QStringLiteral(":/controls/story_grid_pinned_shadow");
    if(key==QLatin1String("story_grid_check")) return QStringLiteral(":/controls/story_grid_check");
    if(key==QLatin1String("story_album_add")) return QStringLiteral(":/controls/story_album_add");
    if(key==QLatin1String("story_album_reorder")) return QStringLiteral(":/controls/story_album_reorder.svg");
    if(key==QLatin1String("story_recent")) return QStringLiteral(":/controls/story_recent");
    if(key==QLatin1String("story_archive")) return QStringLiteral(":/controls/story_archive");
    if(key==QLatin1String("story_viewed_date")) return QStringLiteral(":/controls/story_viewed_date");
    if(key==QLatin1String("story_reposted_date")) return QStringLiteral(":/controls/story_reposted_date");
    if(key==QLatin1String("story_forwarded_date")) return QStringLiteral(":/controls/story_forwarded_date");
    // Current source consumers override the preserved reference archive.
    if(key==QLatin1String("qr_share_when_online")) return QStringLiteral(":/controls/qr_share_when_online");
    if(key==QLatin1String("qr_share_paid_star")) return QStringLiteral(":/controls/qr_share_paid_star");
    if(key==QLatin1String("peer_qr_fee_star")) return QStringLiteral(":/controls/peer_qr_fee_star.svg");
    if(key==QLatin1String("peer_qr_reset")) return QStringLiteral(":/controls/peer_qr_reset.svg");
    if(key==QLatin1String("peer_qr_timer_off")) return QStringLiteral(":/controls/peer_qr_timer_off.svg");
    if(key==QLatin1String("send_media_once")) return QStringLiteral(":/native/spoiler/audio_once");
    if(key==QLatin1String("send_media_spoiler")) return QStringLiteral(":/native/spoiler/menu_spoiler");
    if(key==QLatin1String("send_media_ttl")) return QStringLiteral(":/native/spoiler/menu_ttl");
    if(key==QLatin1String("send_media_check")) return QStringLiteral(":/native/spoiler/menu_check");
    if(key==QLatin1String("send_media_hd")) return QStringLiteral(":/native/spoiler/menu_quality.svg");
    if(key==QLatin1String("attach")) return QStringLiteral(":/controls/input_attach");
    if(key==QLatin1String("photo_undo")) return QStringLiteral(":/controls/photo_undo.svg");
    if(key==QLatin1String("photo_crop_ratio")) return QStringLiteral(":/controls/photo_crop_ratio.svg");
    if(key==QLatin1String("photo_cover_clear")) return QStringLiteral(":/controls/photo_cover_clear");
    if(key==QLatin1String("photo_redo")) return QStringLiteral(":/controls/photo_redo.svg");
    if(key==QLatin1String("send_file_more")) return QStringLiteral(":/controls/send_media_more.svg");
    if(key==QLatin1String("video_editor_gif")) return QStringLiteral(":/controls/video_editor_gif");
    if(key==QLatin1String("video_editor_play")) return QStringLiteral(":/controls/video_editor_play");
    if(key==QLatin1String("send_file_remove")) return QStringLiteral(":/controls/send_media_cross.svg");
    const auto path=icon_paths().value(key);
    return path.isEmpty() ? QString() : QStringLiteral(":/native/icons/")+path;
}

QImage tinted(QImage mask, const QColor& color) {
    mask = mask.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&mask);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(mask.rect(), color);
    return mask;
}

QImage qr_share_source_tint(QImage mask,const QColor& color) {
    // style_core.cpp colorizeImage and animation_value.h shifted(QColor):
    // retain the source's two 8-bit shifts, including low-opacity edge pixels.
    mask=mask.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage result(mask.size(),QImage::Format_ARGB32_Premultiplied);
    const int alpha=color.alpha(),red=(color.red()*(alpha+1))>>8;
    const int green=(color.green()*(alpha+1))>>8,blue=(color.blue()*(alpha+1))>>8;
    for(int y=0;y<mask.height();++y){
        const auto* input=reinterpret_cast<const QRgb*>(mask.constScanLine(y));
        auto* output=reinterpret_cast<QRgb*>(result.scanLine(y));
        for(int x=0;x<mask.width();++x){const int opacity=qAlpha(input[x])+1;output[x]=qRgba((red*opacity)>>8,(green*opacity)>>8,(blue*opacity)>>8,(alpha*opacity)>>8);}
    }
    result.setDevicePixelRatio(mask.devicePixelRatio());return result;
}

QImage icon_alpha_mask(const QImage& encoded) {
    return grayscale_icon_coverage(encoded);
}

QRect ink_bounds(const QImage& mask) {
    int left = mask.width(), top = mask.height(), right = -1, bottom = -1;
    for (int y = 0; y != mask.height(); ++y) {
        const auto pixels = reinterpret_cast<const QRgb*>(mask.constScanLine(y));
        for (int x = 0; x != mask.width(); ++x) {
            if (!qAlpha(pixels[x])) continue;
            left = std::min(left, x); right = std::max(right, x);
            top = std::min(top, y); bottom = std::max(bottom, y);
        }
    }
    return right < left ? QRect() : QRect(QPoint(left, top), QPoint(right, bottom));
}

// Source GenerateSmallComplexGradient and ChatTheme half-step rotation sequence.
// Keep float arithmetic and truncation order; default phase0 remains identical.
QImage make_light_gradient(int step) {
    const int doubled=(720-45*((step%16+16)%16))%720;
    const int phase=(((doubled%2) ? doubled-45 : doubled)/2%360)/45;
    const float progress=(doubled%2) ? .5f : 1.f;
    constexpr auto size = 64;
    constexpr std::array<std::array<float, 2>, 8> positions{{
        {{0.80f, 0.10f}}, {{0.60f, 0.20f}}, {{0.35f, 0.25f}}, {{0.25f, 0.60f}},
        {{0.20f, 0.90f}}, {{0.40f, 0.80f}}, {{0.65f, 0.75f}}, {{0.75f, 0.40f}}
    }};
    constexpr std::array<std::array<float, 3>, 4> colors{{
        {{219.f, 221.f, 187.f}}, {{107.f, 165.f, 135.f}},
        {{213.f, 216.f, 141.f}}, {{136.f, 184.f, 132.f}}
    }};
    QImage small(size, size, QImage::Format_RGB32);
    for (int y = 0; y != size; ++y) {
        auto pixels = reinterpret_cast<QRgb*>(small.scanLine(y));
        const auto center_y = y * (1.f / size) - 0.5f;
        for (int x = 0; x != size; ++x) {
            const auto center_x = x * (1.f / size) - 0.5f;
            const auto distance = std::sqrt(center_x * center_x + center_y * center_y);
            const auto swirl = 0.35f * distance;
            const auto theta = swirl * swirl * 0.8f * 8.f;
            const auto sine = std::sin(theta);
            const auto cosine = std::cos(theta);
            const auto px = std::clamp(0.5f + center_x * cosine - center_y * sine, 0.f, 1.f);
            const auto py = std::clamp(0.5f + center_x * sine + center_y * cosine, 0.f, 1.f);
            float sum = 0.f, red = 0.f, green = 0.f, blue = 0.f;
            for (int i = 0; i != 4; ++i) {
                const auto previous_x = positions[(phase + 1 + i * 2)%8][0];
                const auto previous_y = 1.f - positions[(phase + 1 + i * 2)%8][1];
                const auto current_x = positions[(phase + i * 2)%8][0];
                const auto current_y = 1.f - positions[(phase + i * 2)%8][1];
                const auto color_x = previous_x + (current_x - previous_x) * progress;
                const auto color_y = previous_y + (current_y - previous_y) * progress;
                const auto dx = px - color_x;
                const auto dy = py - color_y;
                const auto weight = std::max(0.f, 0.9f - std::sqrt(dx * dx + dy * dy));
                const auto square = weight * weight;
                const auto fourth = square * square;
                sum += fourth;
                red += fourth * colors[i][0];
                green += fourth * colors[i][1];
                blue += fourth * colors[i][2];
            }
            pixels[x] = qRgb(int(red / sum), int(green / sum), int(blue / sum));
        }
    }
    const auto original = small.scaled(512, 512, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    auto result = original.copy();
    // Native DitherGeneric<3> samples neighboring pixels with random +/-4 shifts.
    // Use a fixed seed so repeated captures are stable; this changes only noise,
    // not the source's color field, gradient scale or composition.
    std::mt19937 random(0x544744U);
    for (int y = 0; y != result.height(); ++y) {
        auto pixels = reinterpret_cast<QRgb*>(result.scanLine(y));
        for (int x = 0; x != result.width(); ++x) {
            const auto shift = random() & 0xffU;
            const auto sx = std::clamp(x + int(shift & 7U) - 4, 0, original.width() - 1);
            const auto sy = std::clamp(y + int((shift >> 4) & 7U) - 4, 0, original.height() - 1);
            pixels[x] = reinterpret_cast<const QRgb*>(original.constScanLine(sy))[sx];
        }
    }
    return result;
}

QImage make_wallpaper(QSize size, qreal ratio, bool dark, QColor base,int phase) {
    const auto pixel_size = QSize(qCeil(size.width() * ratio), qCeil(size.height() * ratio));
    QImage result(pixel_size, QImage::Format_ARGB32_Premultiplied);
    result.setDevicePixelRatio(ratio);
    result.fill(base);
    QPainter painter(&result);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (!dark) {
        static std::array<QImage,16> gradients;
        auto& gradient=gradients[(phase%16+16)%16];
        if(gradient.isNull()) gradient=make_light_gradient(phase);
        painter.drawImage(QRect(QPoint(), size), gradient);
    }
    static const auto pattern = [] {
        QSvgRenderer renderer(QStringLiteral(":/native/wallpaper/background.svg"));
        if (!renderer.isValid()) return QImage();
        // Native ReadBackgroundImage rasterizes this SVG at its default size
        // (1440x2960, also the source's maximum), then smooth-scales the raster.
        QImage image(renderer.defaultSize(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        renderer.render(&painter, image.rect());
        painter.end();
        return image;
    }();
    if (pattern.isNull()) {
        painter.end();
        return result;
    }
    // Equivalent to prepared.scaled(area.height*dpr, area.height*dpr,
    // KeepAspectRatio): the tall source pattern fits height, then repeats in X.
    const auto tile_height = pixel_size.height();
    auto tile = pattern.scaled(tile_height, tile_height, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const auto tile_width = tile.width();
    if (dark) tile = tinted(std::move(tile), Qt::white);
    tile.setDevicePixelRatio(ratio);
    const auto logical_width = tile_width / ratio;
    const auto count = int(std::ceil(size.width() / logical_width));
    const auto columns = ((count / 2) * 2) + 1;
    const auto shift = int((pixel_size.width() - columns * tile_width) / 2) / ratio;
    painter.setCompositionMode(dark ? QPainter::CompositionMode_SourceOver
                                    : QPainter::CompositionMode_SoftLight);
    painter.setOpacity(dark ? 0.045 : 0.5);
    for (int x = 0; x != columns; ++x) {
        painter.drawImage(QPointF(shift + x * logical_width, 0), tile);
    }
    painter.end();
    return result;
}

} // namespace

// Derived from Telegram Desktop FallbackList (GPL-3.0-or-later).
// Source SHA-256:66beeadad4427e3e6ced0d824f2bc16574e0eff234d95ddecc909e2f5183dea0; all231 calling-code records retained.
QVector<int> native_phone_groups(const QString& calling_code,const QString& tail_digits) {
    struct Rule { QString code,prefix; QVector<int> groups; };
    static const QVector<Rule> rules={
        {QStringLiteral("376"),QStringLiteral(""),{2,2,2}},
        {QStringLiteral("971"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("93"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("1268"),QStringLiteral(""),{3,4}},
        {QStringLiteral("1264"),QStringLiteral(""),{3,4}},
        {QStringLiteral("355"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("374"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("244"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("54"),QStringLiteral(""),{}},
        {QStringLiteral("1684"),QStringLiteral(""),{3,4}},
        {QStringLiteral("43"),QStringLiteral(""),{1,8}},
        {QStringLiteral("61"),QStringLiteral(""),{1,4,4}},
        {QStringLiteral("297"),QStringLiteral(""),{3,4}},
        {QStringLiteral("994"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("387"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("1246"),QStringLiteral(""),{3,4}},
        {QStringLiteral("880"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("32"),QStringLiteral(""),{3,2,2,2}},
        {QStringLiteral("226"),QStringLiteral(""),{2,2,2,2}},
        {QStringLiteral("359"),QStringLiteral(""),{}},
        {QStringLiteral("973"),QStringLiteral(""),{4,4}},
        {QStringLiteral("257"),QStringLiteral(""),{2,2,4}},
        {QStringLiteral("229"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("1441"),QStringLiteral(""),{3,4}},
        {QStringLiteral("673"),QStringLiteral(""),{3,4}},
        {QStringLiteral("591"),QStringLiteral(""),{1,3,4}},
        {QStringLiteral("599"),QStringLiteral(""),{}},
        {QStringLiteral("55"),QStringLiteral(""),{2,5,4}},
        {QStringLiteral("1242"),QStringLiteral(""),{3,4}},
        {QStringLiteral("975"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("267"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("375"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("501"),QStringLiteral(""),{}},
        {QStringLiteral("1"),QStringLiteral("403"),{3,3,4}},
        {QStringLiteral("243"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("236"),QStringLiteral(""),{2,2,2,2}},
        {QStringLiteral("242"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("41"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("225"),QStringLiteral(""),{2,2,2,4}},
        {QStringLiteral("682"),QStringLiteral(""),{}},
        {QStringLiteral("56"),QStringLiteral(""),{1,4,4}},
        {QStringLiteral("237"),QStringLiteral(""),{4,4}},
        {QStringLiteral("86"),QStringLiteral(""),{3,4,4}},
        {QStringLiteral("57"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("506"),QStringLiteral(""),{4,4}},
        {QStringLiteral("53"),QStringLiteral(""),{1,3,4}},
        {QStringLiteral("238"),QStringLiteral(""),{3,4}},
        {QStringLiteral("599"),QStringLiteral("9"),{}},
        {QStringLiteral("357"),QStringLiteral(""),{4,4}},
        {QStringLiteral("420"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("49"),QStringLiteral(""),{4,7}},
        {QStringLiteral("253"),QStringLiteral(""),{2,2,2,2}},
        {QStringLiteral("45"),QStringLiteral(""),{4,4}},
        {QStringLiteral("1767"),QStringLiteral(""),{3,4}},
        {QStringLiteral("1809"),QStringLiteral(""),{3,4}},
        {QStringLiteral("213"),QStringLiteral(""),{3,2,2,2}},
        {QStringLiteral("593"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("372"),QStringLiteral(""),{4,4}},
        {QStringLiteral("20"),QStringLiteral(""),{2,4,4}},
        {QStringLiteral("291"),QStringLiteral(""),{1,3,3}},
        {QStringLiteral("34"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("251"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("358"),QStringLiteral(""),{}},
        {QStringLiteral("679"),QStringLiteral(""),{3,4}},
        {QStringLiteral("500"),QStringLiteral(""),{}},
        {QStringLiteral("691"),QStringLiteral(""),{}},
        {QStringLiteral("298"),QStringLiteral(""),{3,3}},
        {QStringLiteral("33"),QStringLiteral(""),{1,2,2,2,2}},
        {QStringLiteral("241"),QStringLiteral(""),{1,2,2,2}},
        {QStringLiteral("44"),QStringLiteral(""),{4,6}},
        {QStringLiteral("1473"),QStringLiteral(""),{3,4}},
        {QStringLiteral("995"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("594"),QStringLiteral(""),{}},
        {QStringLiteral("233"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("350"),QStringLiteral(""),{4,4}},
        {QStringLiteral("299"),QStringLiteral(""),{3,3}},
        {QStringLiteral("220"),QStringLiteral(""),{3,4}},
        {QStringLiteral("224"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("590"),QStringLiteral(""),{3,2,2,2}},
        {QStringLiteral("240"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("30"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("502"),QStringLiteral(""),{1,3,4}},
        {QStringLiteral("1671"),QStringLiteral(""),{3,4}},
        {QStringLiteral("245"),QStringLiteral(""),{3,4}},
        {QStringLiteral("592"),QStringLiteral(""),{}},
        {QStringLiteral("852"),QStringLiteral(""),{1,3,4}},
        {QStringLiteral("504"),QStringLiteral(""),{4,4}},
        {QStringLiteral("385"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("509"),QStringLiteral(""),{4,4}},
        {QStringLiteral("36"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("62"),QStringLiteral(""),{3,6}},
        {QStringLiteral("353"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("972"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("91"),QStringLiteral(""),{5,5}},
        {QStringLiteral("246"),QStringLiteral(""),{3,4}},
        {QStringLiteral("964"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("98"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("354"),QStringLiteral(""),{3,4}},
        {QStringLiteral("39"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("1876"),QStringLiteral(""),{3,4}},
        {QStringLiteral("962"),QStringLiteral(""),{1,4,4}},
        {QStringLiteral("81"),QStringLiteral(""),{2,4,4}},
        {QStringLiteral("254"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("996"),QStringLiteral(""),{3,6}},
        {QStringLiteral("855"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("686"),QStringLiteral(""),{4,4}},
        {QStringLiteral("269"),QStringLiteral(""),{3,4}},
        {QStringLiteral("1869"),QStringLiteral(""),{3,4}},
        {QStringLiteral("850"),QStringLiteral(""),{}},
        {QStringLiteral("82"),QStringLiteral(""),{2,4,3}},
        {QStringLiteral("965"),QStringLiteral(""),{4,4}},
        {QStringLiteral("1345"),QStringLiteral(""),{3,4}},
        {QStringLiteral("7"),QStringLiteral("6"),{3,3,2,2}},
        {QStringLiteral("856"),QStringLiteral(""),{2,2,3,3}},
        {QStringLiteral("961"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("1758"),QStringLiteral(""),{3,4}},
        {QStringLiteral("423"),QStringLiteral(""),{3,4}},
        {QStringLiteral("94"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("231"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("266"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("370"),QStringLiteral(""),{3,5}},
        {QStringLiteral("352"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("371"),QStringLiteral(""),{3,5}},
        {QStringLiteral("218"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("212"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("377"),QStringLiteral(""),{4,4}},
        {QStringLiteral("373"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("382"),QStringLiteral(""),{}},
        {QStringLiteral("261"),QStringLiteral(""),{2,2,3,2}},
        {QStringLiteral("692"),QStringLiteral(""),{}},
        {QStringLiteral("389"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("223"),QStringLiteral(""),{4,4}},
        {QStringLiteral("95"),QStringLiteral(""),{}},
        {QStringLiteral("976"),QStringLiteral(""),{2,2,4}},
        {QStringLiteral("853"),QStringLiteral(""),{4,4}},
        {QStringLiteral("1670"),QStringLiteral(""),{3,4}},
        {QStringLiteral("596"),QStringLiteral(""),{}},
        {QStringLiteral("222"),QStringLiteral(""),{4,4}},
        {QStringLiteral("1664"),QStringLiteral(""),{3,4}},
        {QStringLiteral("356"),QStringLiteral(""),{2,2,2,2}},
        {QStringLiteral("230"),QStringLiteral(""),{4,4}},
        {QStringLiteral("960"),QStringLiteral(""),{3,4}},
        {QStringLiteral("265"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("52"),QStringLiteral(""),{}},
        {QStringLiteral("60"),QStringLiteral(""),{2,4,4}},
        {QStringLiteral("258"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("264"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("687"),QStringLiteral(""),{}},
        {QStringLiteral("227"),QStringLiteral(""),{2,2,2,2}},
        {QStringLiteral("672"),QStringLiteral(""),{}},
        {QStringLiteral("234"),QStringLiteral(""),{2,4,4}},
        {QStringLiteral("505"),QStringLiteral(""),{4,4}},
        {QStringLiteral("31"),QStringLiteral(""),{1,2,2,2,2}},
        {QStringLiteral("47"),QStringLiteral(""),{4,4}},
        {QStringLiteral("977"),QStringLiteral(""),{2,4,4}},
        {QStringLiteral("674"),QStringLiteral(""),{}},
        {QStringLiteral("683"),QStringLiteral(""),{}},
        {QStringLiteral("64"),QStringLiteral(""),{4,4}},
        {QStringLiteral("968"),QStringLiteral(""),{4,4}},
        {QStringLiteral("507"),QStringLiteral(""),{4,4}},
        {QStringLiteral("51"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("689"),QStringLiteral(""),{}},
        {QStringLiteral("675"),QStringLiteral(""),{}},
        {QStringLiteral("63"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("92"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("48"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("508"),QStringLiteral(""),{}},
        {QStringLiteral("1787"),QStringLiteral(""),{3,4}},
        {QStringLiteral("970"),QStringLiteral(""),{3,2,4}},
        {QStringLiteral("351"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("680"),QStringLiteral(""),{}},
        {QStringLiteral("595"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("974"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("262"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("40"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("381"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("7"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("250"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("966"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("677"),QStringLiteral(""),{}},
        {QStringLiteral("248"),QStringLiteral(""),{1,2,2,2}},
        {QStringLiteral("249"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("46"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("65"),QStringLiteral(""),{4,4}},
        {QStringLiteral("247"),QStringLiteral(""),{}},
        {QStringLiteral("386"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("421"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("232"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("378"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("221"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("252"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("597"),QStringLiteral(""),{3,4}},
        {QStringLiteral("211"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("239"),QStringLiteral(""),{2,5}},
        {QStringLiteral("503"),QStringLiteral(""),{4,4}},
        {QStringLiteral("1721"),QStringLiteral(""),{3,4}},
        {QStringLiteral("963"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("268"),QStringLiteral(""),{4,4}},
        {QStringLiteral("1649"),QStringLiteral(""),{3,4}},
        {QStringLiteral("235"),QStringLiteral(""),{2,2,2,2}},
        {QStringLiteral("228"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("66"),QStringLiteral(""),{1,4,4}},
        {QStringLiteral("992"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("690"),QStringLiteral(""),{}},
        {QStringLiteral("670"),QStringLiteral(""),{}},
        {QStringLiteral("993"),QStringLiteral(""),{2,6}},
        {QStringLiteral("216"),QStringLiteral(""),{2,3,3}},
        {QStringLiteral("676"),QStringLiteral(""),{}},
        {QStringLiteral("90"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("1868"),QStringLiteral(""),{3,4}},
        {QStringLiteral("688"),QStringLiteral(""),{}},
        {QStringLiteral("886"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("255"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("380"),QStringLiteral(""),{2,3,2,2}},
        {QStringLiteral("256"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("1"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("598"),QStringLiteral(""),{1,3,4}},
        {QStringLiteral("998"),QStringLiteral(""),{2,3,2,2}},
        {QStringLiteral("1784"),QStringLiteral(""),{3,4}},
        {QStringLiteral("58"),QStringLiteral(""),{3,3,4}},
        {QStringLiteral("1284"),QStringLiteral(""),{3,4}},
        {QStringLiteral("1340"),QStringLiteral(""),{3,4}},
        {QStringLiteral("84"),QStringLiteral(""),{}},
        {QStringLiteral("678"),QStringLiteral(""),{}},
        {QStringLiteral("681"),QStringLiteral(""),{}},
        {QStringLiteral("685"),QStringLiteral(""),{}},
        {QStringLiteral("383"),QStringLiteral(""),{4,4}},
        {QStringLiteral("967"),QStringLiteral(""),{3,3,3}},
        {QStringLiteral("27"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("260"),QStringLiteral(""),{2,3,4}},
        {QStringLiteral("263"),QStringLiteral(""),{2,3,4}},
    };
    const Rule* selected=nullptr;
    for(const auto& rule:rules) if(rule.code==calling_code && (rule.prefix.isEmpty() || tail_digits.startsWith(rule.prefix))
        && (!selected || rule.prefix.size()>selected->prefix.size())) selected=&rule;
    return selected ? selected->groups : QVector<int>{};
}

const QVector<CountryChoice>& native_countries() {
    static const QVector<CountryChoice> result = {
#include "countries/countries.inc"
    };
    return result;
}

int native_emoji_count() { return emoji_registry().texts.size(); }
int native_emoji_length(QStringView text) {
    const auto& nodes=emoji_registry().trie;int node=0,result=0,position=0;
    while(position<text.size()) {
        const int next=nodes[node].next.value(text[position].unicode(),-1);if(next<0) break;
        node=next;++position;const bool postfix=position<text.size() && text[position]==QChar(0xfe0f);if(postfix) ++position;
        if(nodes[node].index>=0 && (!nodes[node].postfixRequired || postfix)) result=position;
    }
    return result;
}
QStringList native_emoji_category(int category) {
    const auto& data=emoji_registry(); QStringList result;
    if(category<0 || category>=7 || category>=data.categories.size()) return result;
    for(const auto index:data.categories[category]) result.push_back(data.texts[index]); return result;
}
QStringList native_emoji_variants(const QString& token) {
    auto index=emoji_index(token); const auto& data=emoji_registry(); if(index<0) return {};
    if(data.colored[index]) for(int offset=1;offset<=5 && index-offset>=0;++offset) if(data.variated[index-offset]) { index-=offset; break; }
    QStringList result{data.texts[index]}; if(data.variated[index] && index+5<data.texts.size()) for(int i=1;i<=5;++i) result.push_back(data.texts[index+i]); return result;
}
QPixmap native_emoji_pixmap(const QString& token,int side,qreal device_pixel_ratio) {
    const auto index=emoji_index(token); if(index<0 || side<=0) return {};
    const auto screen=QGuiApplication::primaryScreen(); const auto ratio=device_pixel_ratio>0 ? device_pixel_ratio : screen ? screen->devicePixelRatio() : 1.;
    if(!std::isfinite(ratio) || ratio<=0 || ratio>8.) return {};
    static std::array<QImage,8> sheets; const int page=index/512; auto& sheet=sheets[page];
    if(sheet.isNull()) sheet=QImage(QString(":/native/emoji/emoji_%1.png").arg(page+1)).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QRect cell(index%32*72,index/32%16*72,72,72); if(sheet.isNull() || !sheet.rect().contains(cell)) return {};
    const int pixels=std::max(1,qRound(side*ratio)); auto pixmap=QPixmap::fromImage(sheet.copy(cell).scaled(pixels,pixels,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)); pixmap.setDevicePixelRatio(ratio); return pixmap;
}

QImage native_story_toast_frame(bool pin,int frame,qreal ratio) {
    if(frame<0||frame>=60||!std::isfinite(ratio)||ratio<=0.||ratio>8.)return {};
    const int scale=qCeil(ratio);static std::array<std::array<QImage,8>,2> atlases;
    auto& atlas=atlases[pin?0:1][scale-1];
    if(atlas.isNull())atlas.load(QString(":/story_toasts/%1@%2x.png").arg(pin?"pin":"unpin").arg(scale));
    if(atlas.size()!=QSize(200*scale,120*scale))return {};
    auto result=atlas.copy(QRect((frame%10)*20*scale,(frame/10)*20*scale,20*scale,20*scale));result.setDevicePixelRatio(scale);return result;
}

FontRegistration register_native_fonts() {
    static const auto registration = [] {
        FontRegistration result;
        const auto load = [&](const char* name) {
            const auto id = QFontDatabase::addApplicationFont(
                QStringLiteral(":/controls/fonts/") + QString::fromLatin1(name));
            if (id < 0) return false;
            const auto families = QFontDatabase::applicationFontFamilies(id);
            if (families.isEmpty()) return false;
            if (result.family.isEmpty()) result.family = families.front();
            return true;
        };
        result.regular = load("OpenSans-Regular.ttf");
        result.italic = load("OpenSans-Italic.ttf");
        result.semibold = load("OpenSans-SemiBold.ttf");
        result.semibold_italic = load("OpenSans-SemiBoldItalic.ttf");
        const auto han_family = QStringLiteral("Noto Sans CJK SC");
        const auto han_font = QFontDatabase::addApplicationFont(
            QStringLiteral(":/localization/fonts/NotoSansCJKsc-Regular.otf"));
        if (han_font >= 0 && QFontDatabase::applicationFontFamilies(han_font).contains(han_family)) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            QFontDatabase::addApplicationFallbackFontFamily(QChar::Script_Han, han_family);
#endif
        } else {
            qWarning("Could not load the bundled Han fallback font.");
        }
        return result;
    }();
    return registration;
}

QStringList native_icon_keys() {
    auto keys = icon_paths().keys();
    keys.sort();
    return keys;
}

// Rounded modules adapted from Desktop App Toolkit lib_qr6fdf60461444ba150e13ac36009c0ffce72c4c83.
// Copyright/license: https://github.com/desktop-app/legal/blob/master/LEGAL
// Existing Nayuki encoding remains separately MIT-licensed in qrcodegen/.
namespace {
struct NativePeerQrData { int size=0; std::vector<bool> values; };
int native_qr_replace_elements(const NativePeerQrData& data) { const int elements=data.size/4; return elements-(data.size-elements)%2; }
void native_qr_prepare(QPainter &p) {
	p.setRenderHints(QPainter::Antialiasing
		| QPainter::SmoothPixmapTransform
		| QPainter::TextAntialiasing);
	p.setPen(Qt::NoPen);
}

QImage native_qr_single(int size, QColor bg, QColor color) {
	auto result = QImage(size, size, QImage::Format_ARGB32_Premultiplied);
	result.fill(bg);
	{
		auto p = QPainter(&result);
		p.setCompositionMode(QPainter::CompositionMode_Source);
		native_qr_prepare(p);
		p.setBrush(color);
		p.drawRoundedRect(
			QRect{ 0, 0, size, size },
			size / 2.,
			size / 2.);
	}
	return result;
}

QImage native_qr_generate(const NativePeerQrData &data, int pixel, QColor fg, QColor bg) {

	const auto replaceElements = native_qr_replace_elements(data);
	const auto replaceFrom = (data.size - replaceElements) / 2;
	const auto replaceTill = (data.size - replaceFrom);
	const auto black = native_qr_single(pixel, bg, fg);
	const auto white = native_qr_single(pixel, fg, bg);
	const auto value = [&](int row, int column) {
		return (row >= 0)
			&& (row < data.size)
			&& (column >= 0)
			&& (column < data.size)
			&& (row < replaceFrom
				|| row >= replaceTill
				|| column < replaceFrom
				|| column >= replaceTill)
			&& data.values[row * data.size + column];
	};
	const auto blackFull = [&](int row, int column) {
		return (value(row - 1, column) && value(row + 1, column))
			|| (value(row, column - 1) && value(row, column + 1));
	};
	const auto whiteCorner = [&](int row, int column, int dx, int dy) {
		return !value(row + dy, column)
			|| !value(row, column + dx)
			|| !value(row + dy, column + dx);
	};
	const auto whiteFull = [&](int row, int column) {
		return whiteCorner(row, column, -1, -1)
			&& whiteCorner(row, column, 1, -1)
			&& whiteCorner(row, column, 1, 1)
			&& whiteCorner(row, column, -1, 1);
	};
	auto result = QImage(
		data.size * pixel,
		data.size * pixel,
		QImage::Format_ARGB32_Premultiplied);
	result.fill(bg);
	{
		auto p = QPainter(&result);
		p.setCompositionMode(QPainter::CompositionMode_Source);
		const auto skip = pixel - pixel / 2;
		const auto brect = [&](int x, int y, int width, int height) {
			p.fillRect(x, y, width, height, fg);
		};
		const auto wrect = [&](int x, int y, int width, int height) {
			p.fillRect(x, y, width, height, bg);
		};
		const auto large = [&](int x, int y) {
			p.setBrush(fg);
			p.drawRoundedRect(
				QRect{ x, y, pixel * 7, pixel * 7 },
				pixel * 2.,
				pixel * 2.);
			p.setBrush(bg);
			p.drawRoundedRect(
				QRect{ x + pixel, y + pixel, pixel * 5, pixel * 5 },
				pixel * 1.5,
				pixel * 1.5);
			p.setBrush(fg);
			p.drawRoundedRect(
				QRect{ x + pixel * 2, y + pixel * 2, pixel * 3, pixel * 3 },
				pixel,
				pixel);

		};
		for (auto row = 0; row != data.size; ++row) {
			for (auto column = 0; column != data.size; ++column) {
				if ((row < 7 && (column < 7 || column >= data.size - 7))
					|| (column < 7 && (row < 7 || row >= data.size - 7))) {
					continue;
				}
				const auto x = column * pixel;
				const auto y = row * pixel;
				if (value(row, column)) {
					if (blackFull(row, column)) {
						brect(x, y, pixel, pixel);
					} else {
						p.drawImage(x, y, black);
						if (value(row - 1, column)) {
							brect(x, y, pixel, pixel / 2);
						} else if (value(row + 1, column)) {
							brect(x, y + skip, pixel, pixel / 2);
						}
						if (value(row, column - 1)) {
							brect(x, y, pixel / 2, pixel);
						} else if (value(row, column + 1)) {
							brect(x + skip, y, pixel / 2, pixel);
						}
					}
				} else if (whiteFull(row, column)) {
					wrect(x, y, pixel, pixel);
				} else {
					p.drawImage(x, y, white);
					if (whiteCorner(row, column, -1, -1)
						&& whiteCorner(row, column, 1, -1)) {
						wrect(x, y, pixel, pixel / 2);
					} else if (whiteCorner(row, column, -1, 1)
						&& whiteCorner(row, column, 1, 1)) {
						wrect(x, y + skip, pixel, pixel / 2);
					}
					if (whiteCorner(row, column, -1, -1)
						&& whiteCorner(row, column, -1, 1)) {
						wrect(x, y, pixel / 2, pixel);
					} else if (whiteCorner(row, column, 1, -1)
						&& whiteCorner(row, column, 1, 1)) {
						wrect(x + skip, y, pixel / 2, pixel);
					}
					if (whiteCorner(row, column, -1, -1)) {
						wrect(x, y, pixel / 2, pixel / 2);
					}
					if (whiteCorner(row, column, 1, -1)) {
						wrect(x + skip, y, pixel / 2, pixel / 2);
					}
					if (whiteCorner(row, column, 1, 1)) {
						wrect(x + skip, y + skip, pixel / 2, pixel / 2);
					}
					if (whiteCorner(row, column, -1, 1)) {
						wrect(x, y + skip, pixel / 2, pixel / 2);
					}
				}
			}
		}

		native_qr_prepare(p);
		large(0, 0);
		large((data.size - 7) * pixel, 0);
		large(0, (data.size - 7) * pixel);
	}
	return result;
}

}

QImage native_qr_gradient(const QSize& target,const std::array<QColor,4>& input,int step) {
    if(target.isEmpty() || target.width()>8192 || target.height()>8192) return {};
    for(const auto& color:input) if(!color.isValid()) return {};
    const int cycle=(step%720+720)%720,phase=cycle/90;
    const float progress=1.f-float(cycle%90)/90.f;
    constexpr auto size = 64;
    constexpr std::array<std::array<float, 2>, 8> positions{{
        {{0.80f, 0.10f}}, {{0.60f, 0.20f}}, {{0.35f, 0.25f}}, {{0.25f, 0.60f}},
        {{0.20f, 0.90f}}, {{0.40f, 0.80f}}, {{0.65f, 0.75f}}, {{0.75f, 0.40f}}
    }};
    std::array<std::array<float,3>,4> colors; for(int i=0;i<4;++i) colors[i]={float(input[i].red()),float(input[i].green()),float(input[i].blue())};
    QImage small(size, size, QImage::Format_RGB32);
    for (int y = 0; y != size; ++y) {
        auto pixels = reinterpret_cast<QRgb*>(small.scanLine(y));
        const auto center_y = y * (1.f / size) - 0.5f;
        for (int x = 0; x != size; ++x) {
            const auto center_x = x * (1.f / size) - 0.5f;
            const auto distance = std::sqrt(center_x * center_x + center_y * center_y);
            const auto swirl = 0.35f * distance;
            const auto theta = swirl * swirl * 0.8f * 8.f;
            const auto sine = std::sin(theta);
            const auto cosine = std::cos(theta);
            const auto px = std::clamp(0.5f + center_x * cosine - center_y * sine, 0.f, 1.f);
            const auto py = std::clamp(0.5f + center_x * sine + center_y * cosine, 0.f, 1.f);
            float sum = 0.f, red = 0.f, green = 0.f, blue = 0.f;
            for (int i = 0; i != 4; ++i) {
                const auto previous_x = positions[(phase + 1 + i * 2)%8][0];
                const auto previous_y = 1.f - positions[(phase + 1 + i * 2)%8][1];
                const auto current_x = positions[(phase + i * 2)%8][0];
                const auto current_y = 1.f - positions[(phase + i * 2)%8][1];
                const auto color_x = previous_x + (current_x - previous_x) * progress;
                const auto color_y = previous_y + (current_y - previous_y) * progress;
                const auto dx = px - color_x;
                const auto dy = py - color_y;
                const auto weight = std::max(0.f, 0.9f - std::sqrt(dx * dx + dy * dy));
                const auto square = weight * weight;
                const auto fourth = square * square;
                sum += fourth;
                red += fourth * colors[i][0];
                green += fourth * colors[i][1];
                blue += fourth * colors[i][2];
            }
            pixels[x] = qRgb(int(red / sum), int(green / sum), int(blue / sum));
        }
    }
    return small.scaled(target,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
}

QImage native_peer_qr_mask(const QString& text,int scale) {
    if(text.isEmpty() || scale<1 || scale>8) return {};
    const auto utf8=text.toUtf8(); if(utf8.size()>2953) return {};
    try {
        const bool explicitUtf8=utf8.contains('\0') || std::any_of(utf8.begin(),utf8.end(),[](unsigned char value) { return value>=128; });
        const auto code=explicitUtf8 ? qrcodegen::QrCode::encodeSegments({qrcodegen::QrSegment::makeEci(26),qrcodegen::QrSegment::makeBytes(std::vector<std::uint8_t>(utf8.begin(),utf8.end()))},qrcodegen::QrCode::Ecc::MEDIUM) : qrcodegen::QrCode::encodeText(utf8.constData(),qrcodegen::QrCode::Ecc::MEDIUM);
        NativePeerQrData data; data.size=code.getSize(); data.values.reserve(data.size*data.size); for(int row=0;row<data.size;++row) for(int col=0;col<data.size;++col) data.values.push_back(code.getModule(row,col));
        const int pixel=std::max(1,200/data.size)*scale; auto image=native_qr_generate(data,pixel,Qt::white,Qt::transparent);
        {
            QPainter p(&image); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen); p.setBrush(Qt::white); const int margin=int((image.width()-image.width()*.175)/2); const auto center=image.rect().adjusted(margin,margin,-margin,-margin); p.drawEllipse(center); p.setCompositionMode(QPainter::CompositionMode_Clear);
            QSvgRenderer plane(QStringLiteral(":/native/icons/plane_white.svg")); if(!plane.isValid()) return {}; plane.render(&p,QRectF(center));
        }
        return image.scaled(248*scale,248*scale,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
    } catch(const std::length_error&) { return {}; }
}

NativePeerQrMatrix native_peer_qr_matrix(const QString& text) {
    const auto utf8=text.toUtf8();if(utf8.isEmpty()||utf8.size()>2953||utf8.contains('\0'))return {};
    try {
        const auto code=qrcodegen::QrCode::encodeText(utf8.constData(),qrcodegen::QrCode::Ecc::MEDIUM);
        NativePeerQrMatrix result;result.size=code.getSize();result.values.reserve(result.size*result.size);for(int row=0;row<result.size;++row)for(int col=0;col<result.size;++col)result.values.push_back(code.getModule(row,col));return result;
    }catch(const std::length_error&){return {};}
}

QImage native_peer_qr_image(const QString& text,int side,const QColor& ink,int scale) {
    if(!ink.isValid()||side<1||side>1024||scale<1||scale>8||side*scale>4096)return {};
    const auto encoded=native_peer_qr_matrix(text);if(encoded.size<=0)return {};
    const NativePeerQrData data{encoded.size,encoded.values};const int physical=side*scale,pixel=(2*physical+data.size-1)/data.size;
    auto result=native_qr_generate(data,pixel,ink,Qt::transparent).scaled(physical,physical,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);result.setDevicePixelRatio(scale);return result;
}

QPixmap qr_pixmap(const QString& text, int side, const QColor& foreground,
                 const QColor& background, qreal device_pixel_ratio) {
    if (text.isEmpty() || side <= 0 || !foreground.isValid() || !background.isValid()
        || foreground == background) return {};
    auto ratio = device_pixel_ratio;
    if (ratio == 0.) {
        const auto screen = QGuiApplication::primaryScreen();
        ratio = screen ? screen->devicePixelRatio() : 1.;
    }
    if (!std::isfinite(ratio) || ratio <= 0. || side * ratio > 8192.) return {};
    const auto pixels = qRound(side * ratio);
    if (pixels <= 0) return {};
    const auto utf8 = text.toUtf8();
    // QR byte-mode capacity cannot exceed this, even at version 40 / low ECC.
    if (utf8.size() > 2953) return {};
    try {
        const auto begin = reinterpret_cast<const std::uint8_t*>(utf8.constData());
        const auto bytes = std::vector<std::uint8_t>(begin, begin + utf8.size());
        const auto qr = qrcodegen::QrCode::encodeSegments({
            qrcodegen::QrSegment::makeEci(26), // UTF-8, never truncate embedded NUL.
            qrcodegen::QrSegment::makeBytes(bytes)
        }, qrcodegen::QrCode::Ecc::MEDIUM);
        constexpr auto quiet = 4;
        const auto unit = pixels / (qr.getSize() + 2 * quiet);
        if (unit < 1) return {};
        QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
        if (image.isNull()) return {};
        image.fill(background);
        {
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing, false);
            painter.setPen(Qt::NoPen);
            painter.setBrush(foreground);
            const auto origin = (pixels - qr.getSize() * unit) / 2;
            for (int y = 0; y != qr.getSize(); ++y) {
                for (int x = 0; x != qr.getSize(); ++x) {
                    if (qr.getModule(x, y)) {
                        painter.drawRect(origin + x * unit, origin + y * unit, unit, unit);
                    }
                }
            }
        }
        image.setDevicePixelRatio(ratio);
        return QPixmap::fromImage(image);
    } catch (const std::length_error&) {
        return {};
    }
}

QImage native_grayscale_mask(const QImage& encoded,const QColor& color) {
    if(encoded.isNull() || !color.isValid()) return {};
    return tinted(icon_alpha_mask(encoded),color);
}

QIcon application_grayscale_icon(const QString& resourceBase,const QColor& color) {
    QIcon result;
    for(int scale=1;scale<=3;++scale) {
        const auto suffix=scale==1 ? QString() : QString("@%1x").arg(scale);
        QImage image(resourceBase+suffix+".png"); if(image.isNull()) continue;
        image.setDevicePixelRatio(scale); result.addPixmap(QPixmap::fromImage(native_grayscale_mask(image,color)));
    }
    return result;
}

QImage native_mask_image(const QString& key,int scale,const QColor& color) {
    const auto path=icon_resource_base(key); if(path.isEmpty() || path.endsWith(".svg") || scale<1 || scale>3 || !color.isValid()) return {};
    const auto suffix=scale==1 ? QString() : QString("@%1x").arg(scale); const QImage encoded(path+suffix+".png"); if(encoded.isNull()) return {};
    auto result=tinted(icon_alpha_mask(encoded),color); result.setDevicePixelRatio(scale); return result;
}

QIcon native_icon(const QString& key, int side, const QColor& color) {
    if (side <= 0 || side > 512 || !color.isValid()) return {};
    const auto path = icon_resource_base(key);
    if (path.isEmpty()) return {};
    static QCache<QString, QIcon> cache(256);
    const auto cache_key = key + QLatin1Char('/') + QString::number(side)
        + QLatin1Char('/') + QString::number(color.rgba());
    if (const auto found = cache.object(cache_key)) return *found;
    const bool settings_star = key == QLatin1String("settings_premium")
        || key == QLatin1String("settings_stars");
    QFont star_font(QStringLiteral("Open Sans"));
    // AddPremiumStar uses settingsButtonNoIcon's boxTextStyle (14px),
    // rather than the13px default settings font.
    star_font.setPixelSize(14);
    const int svg_side = key==QLatin1String("dialog_mention") ? 18 : key==QLatin1String("peer_qr_fee_star") ? 11 : key.startsWith(QLatin1String("peer_qr_")) ? 24 : key==QLatin1String("poll_outline_poll_attach") ? 26 : key==QLatin1String("story_album_reorder") || key==QLatin1String("photo_undo") || key==QLatin1String("photo_redo") || key.startsWith(QLatin1String("send_file_")) || key.startsWith(QLatin1String("poll_")) || key.startsWith(QLatin1String("header_")) ? 24 : settings_star ? QFontMetrics(star_font).ascent() : key==QLatin1String("contact_birthday") || key.startsWith(QLatin1String("photo_text_")) ? 22 : 23;
    QIcon result;
    for (int scale = 1; scale <= 3; ++scale) {
        const auto suffix = scale == 1 ? QString() : QStringLiteral("@%1x").arg(scale);
        QImage mask;
        if (path.endsWith(QLatin1String(".svg"))) {
            // info.style explicitly requests these original 24px vectors as
            // profile/*-23x23 icons. Render each DPR from the original vector.
            QSvgRenderer renderer(path);
            if (!renderer.isValid()) continue;
            mask = QImage(svg_side * scale, svg_side * scale, QImage::Format_ARGB32_Premultiplied);
            mask.fill(Qt::transparent);
            QPainter painter(&mask);
            renderer.render(&painter, mask.rect());
        } else {
            mask.load(path + suffix + QStringLiteral(".png"));
            if (!mask.isNull()) mask = icon_alpha_mask(mask);
        }
        if (mask.isNull()) continue;
        if(key==QLatin1String("poll_media_edit")) { QImage offset(24*scale,24*scale,QImage::Format_ARGB32_Premultiplied); offset.fill(Qt::transparent); { QPainter painter(&offset); painter.drawImage(QPoint(2*scale,3*scale),mask); } mask=std::move(offset); }
        auto ink = ink_bounds(mask);
        if (ink.isEmpty()) continue;
        const auto emoji_face = key == QLatin1String("smile");
        if (emoji_face) {
            ink = ink.united(QRect(mask.width() / 4, mask.height() / 4,
                                  mask.width() / 2, mask.height() / 2));
        }
        // Native canvases include substantial empty padding: attach is 40x40,
        // but its ink is only 19x22. A 28px button canvas must not shrink that
        // ink to 13x15 merely to preserve invisible source padding.
        const auto factor = std::min({1., double(side * scale) / ink.width(),
                                          double(side * scale) / ink.height()});
        if (factor < 1.) {
            mask = mask.scaled(std::max(1, qRound(mask.width() * factor)),
                               std::max(1, qRound(mask.height() * factor)),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        for (const auto mode : {QIcon::Normal, QIcon::Active, QIcon::Selected, QIcon::Disabled}) {
            auto tint = color;
            if (mode == QIcon::Disabled) tint.setAlphaF(tint.alphaF() * 0.45);
            QImage canvas(side * scale, side * scale, QImage::Format_ARGB32_Premultiplied);
            canvas.fill(Qt::transparent);
            {
                QPainter painter(&canvas);
                const auto position = QPoint((canvas.width() - mask.width()) / 2,
                                              (canvas.height() - mask.height()) / 2);
                if (settings_star) {
                    // AddPremiumStar uses a colored SVG, not a monochrome mask.
                    painter.setOpacity(mode == QIcon::Disabled ? 0.45 : 1.);
                    painter.drawImage(position, mask);
                    painter.setOpacity(1.);
                } else {
                    painter.drawImage(position,(key==QLatin1String("qr_share_when_online")||key==QLatin1String("qr_share_paid_star"))?qr_share_source_tint(mask,tint):tinted(mask,tint));
                }
                if (emoji_face) {
                    // Official Ui::EmojiButton paints this circle separately
                    // from input_smile_face: quarter-canvas inset, 1.5px line.
                    // Mirror its static state for each DPR and QIcon mode.
                    const auto skip_x = mask.width() / 4;
                    const auto skip_y = mask.height() / 4;
                    const auto inner = QRect(position + QPoint(skip_x, skip_y),
                        QSize(mask.width() - 2 * skip_x, mask.height() - 2 * skip_y));
                    QPen pen(tint);
                    pen.setWidthF(1.5 * scale * factor);
                    pen.setCapStyle(Qt::RoundCap);
                    painter.setRenderHint(QPainter::Antialiasing, true);
                    painter.setPen(pen);
                    painter.setBrush(Qt::NoBrush);
                    painter.drawEllipse(inner);
                }
            }
            canvas.setDevicePixelRatio(scale);
            const auto pixmap = QPixmap::fromImage(canvas);
            result.addPixmap(pixmap, mode, QIcon::Off);
            result.addPixmap(pixmap, mode, QIcon::On);
        }
    }
    if (!result.isNull()) cache.insert(cache_key, new QIcon(result));
    return result;
}

QIcon native_contact_action_icon(const QString& name, int frame, const QColor& color) {
    if ((name != QLatin1String("photo_suggest_icon") && name != QLatin1String("camera_outline"))
        || frame < 0 || frame > 21 || !color.isValid()) return {};
    static QCache<QString, QIcon> cache(256);
    static QCache<QString, QImage> atlases(6);
    const auto key = name + QLatin1Char('/') + QString::number(frame)
        + QLatin1Char('/') + QString::number(color.rgba());
    if (const auto found = cache.object(key)) return *found;
    QIcon result;
    for (int scale = 1; scale <= 3; ++scale) {
        const auto path = QStringLiteral(":/native/contact/%1@%2x.png").arg(name).arg(scale);
        auto* atlas = atlases.object(path);
        if (!atlas) {
            QImage loaded(path);
            if (loaded.size() != QSize(44 * 22 * scale, 44 * scale)) continue;
            atlas = new QImage(std::move(loaded));
            atlases.insert(path, atlas);
        }
        const auto mask = atlas->copy(frame * 44 * scale, 0, 44 * scale, 44 * scale);
        for (const auto mode : {QIcon::Normal, QIcon::Active, QIcon::Selected, QIcon::Disabled}) {
            auto ink = color;
            if (mode == QIcon::Disabled) ink.setAlphaF(ink.alphaF() * .45);
            auto image = tinted(mask, ink);
            image.setDevicePixelRatio(scale);
            const auto pixmap = QPixmap::fromImage(image);
            result.addPixmap(pixmap, mode, QIcon::Off);
            result.addPixmap(pixmap, mode, QIcon::On);
        }
    }
    if (!result.isNull()) cache.insert(key, new QIcon(result));
    return result;
}

QIcon native_photo_tool_icon(const QString& name, int frame) {
    if (!QStringList{"pen","arrow","marker","blur","eraser"}.contains(name) || frame<0 || frame>=30) return {};
    static QCache<QString,QImage> atlases(15);
    static QCache<QString,QIcon> icons(150);
    const auto key=name+QLatin1Char('/')+QString::number(frame);
    if(const auto cached=icons.object(key)) return *cached;
    QIcon result;
    for(int scale=1;scale<=3;++scale) {
        const auto path=QStringLiteral(":/native/photo-editor/%1@%2x.png").arg(name).arg(scale);
        auto* atlas=atlases.object(path);
        if(!atlas) {
            QImage loaded(path);
            if(loaded.size()!=QSize(600*scale,20*scale)) continue;
            atlas=new QImage(std::move(loaded)); atlases.insert(path,atlas);
        }
        auto image=atlas->copy(frame*20*scale,0,20*scale,20*scale);
        image.setDevicePixelRatio(scale);
        const auto pixmap=QPixmap::fromImage(image);
        for(auto mode:{QIcon::Normal,QIcon::Active,QIcon::Selected,QIcon::Disabled}) result.addPixmap(pixmap,mode);
    }
    if(!result.isNull()) icons.insert(key,new QIcon(result));
    return result;
}

QPixmap native_ttl_frame(int frame,qreal ratio) {
    if(frame<0 || frame>=180) return {};
    const int scale=std::clamp(int(std::ceil(ratio)),1,3);
    static QCache<int,QImage> atlases(3);
    auto* atlas=atlases.object(scale);
    if(!atlas) { QImage image(QString(":/native/ttl/ttl@%1x.png").arg(scale)); if(image.size()!=QSize(3000*scale,600*scale)) return {}; atlas=new QImage(std::move(image)); atlases.insert(scale,atlas); }
    auto image=atlas->copy((frame%30)*100*scale,(frame/30)*100*scale,100*scale,100*scale); image.setDevicePixelRatio(scale); return QPixmap::fromImage(image);
}

QPixmap native_peer_qr_empty_frame(int frame,qreal ratio) {
    if(frame<0||frame>=180||!std::isfinite(ratio)||ratio<=0)return {};
    const int scale=int(std::ceil(std::clamp(ratio,qreal(1),qreal(3))));
    static QCache<int,QImage> atlases(1);
    auto* atlas=atlases.object(scale);
    if(!atlas){QImage image(QString(":/peer_qr/dog_empty@%1x.png").arg(scale));if(image.size()!=QSize(2400*scale,480*scale))return {};atlas=new QImage(std::move(image));atlases.insert(scale,atlas);}
    auto image=atlas->copy((frame%30)*80*scale,(frame/30)*80*scale,80*scale,80*scale);image.setDevicePixelRatio(scale);return QPixmap::fromImage(image);
}

QPixmap native_report_frame(int frame,qreal ratio) {
    if(frame<0 || frame>=180) return {};
    const int scale=std::clamp(int(std::ceil(ratio)),1,3);
    // One active modal/DPR; keep at most one original animation atlas cached.
    static QCache<int,QImage> atlases(1);
    auto* atlas=atlases.object(scale);
    if(!atlas) { QImage image(QString(":/native/report/blocked_peers_empty@%1x.png").arg(scale)); if(image.size()!=QSize(3600*scale,720*scale)) return {}; atlas=new QImage(std::move(image)); atlases.insert(scale,atlas); }
    auto image=atlas->copy((frame%30)*120*scale,(frame/30)*120*scale,120*scale,120*scale); image.setDevicePixelRatio(scale); return QPixmap::fromImage(image);
}

QPixmap native_sharing_frame(int frame,qreal ratio) {
    if(frame<0 || frame>=90 || !std::isfinite(ratio) || ratio<=0 || ratio>8.) return {};
    const int scale=std::clamp(int(std::ceil(ratio)),1,3);
    // One active modal/DPR; keep at most one original animation atlas cached.
    static QCache<int,QImage> atlases(1);
    auto* atlas=atlases.object(scale);
    if(!atlas) { QImage image(QString(":/native/sharing/stop@%1x.png").arg(scale)); if(image.size()!=QSize(3600*scale,360*scale)) return {}; atlas=new QImage(std::move(image)); atlases.insert(scale,atlas); }
    auto image=atlas->copy((frame%30)*120*scale,(frame/30)*120*scale,120*scale,120*scale); image.setDevicePixelRatio(scale); return QPixmap::fromImage(image);
}

void paint_native_wallpaper(QPainter& painter, const QRect& full_viewport,
                            const QRect& dirty_rect, bool dark, const QColor& base_bg,int phase) {
    const auto clip = full_viewport.intersected(dirty_rect);
    if (clip.isEmpty()) return;
    const auto ratio = painter.device() ? painter.device()->devicePixelRatioF() : 1.;
    struct Cache {
        QSize size;
        qreal ratio = 0;
        bool dark = false;
        QColor base;
        QImage image;
        int phase=0;
    };
    static std::array<Cache,4> caches; static std::size_t next_cache=0;
    const auto base = base_bg.isValid() ? base_bg : QColor(dark ? "#0e1621" : "#dbddbb");
    phase=(phase%16+16)%16;
    Cache* cached=nullptr;
    for(auto& candidate:caches) if(candidate.size==full_viewport.size() && candidate.ratio==ratio && candidate.dark==dark && candidate.base==base && candidate.phase==phase && !candidate.image.isNull()) { cached=&candidate; break; }
    if(!cached) {
        cached=&caches[next_cache++%caches.size()];
        *cached={full_viewport.size(),ratio,dark,base,make_wallpaper(full_viewport.size(),ratio,dark,base,phase),phase};
    }
    const auto& cache=*cached;
    painter.save();
    painter.setClipRect(clip, Qt::IntersectClip);
    painter.drawImage(full_viewport.topLeft(), cache.image);
    painter.restore();
}

// Adapted from pinned Telegram Desktop platform/win/tray_win.cpp
// MonochromeWithDot and window/main_window.cpp WithSmallCounter (GPL-3.0-or-later).
UnreadBadgeState unread_badge_state(const QVector<UnreadBadgeItem>& items,bool includeMuted,bool countMessages,qint64 nowMs) {
    UnreadBadgeState result; bool hasUnmuted=false;
    for(const auto& item:items) {
        const bool muted=item.mutedUntilMs<0 || item.mutedUntilMs>nowMs;
        if(muted && !includeMuted) continue;
        const quint64 units=item.unread ? countMessages ? item.unread : 1 : item.marked ? 1 : 0;
        if(!units) continue;
        result.count=units>std::numeric_limits<quint64>::max()-result.count ? std::numeric_limits<quint64>::max() : result.count+units;
        hasUnmuted|=!muted;
    }
    result.muted=result.count>0 && !hasUnmuted; return result;
}
UnreadBadgeState unread_with_mentions_badge_state(const QVector<UnreadBadgeItem>& items,
        bool include_muted, bool count_messages, bool notify_pinned, qint64 now_ms) {
    std::vector<telegram_like::client::chat::MentionBadgeItem> input;
    input.reserve(items.size());
    for (const auto& item : items) {
        input.push_back({item.unread, item.mutedUntilMs < 0 || item.mutedUntilMs > now_ms,
                         item.marked, item.mentions, item.pinned_mentions});
    }
    const auto result = telegram_like::client::chat::mention_badge_state(
        input, count_messages, include_muted, notify_pinned);
    return {result.count, result.count > 0 && result.muted};
}

QString short_unread_count(quint64 count) {
    quint64 divider = 1;
    QChar suffix;
    if (count >= 1'000'000'000) {
        divider = 1'000'000'000;
        suffix = QLatin1Char('B');
    } else if (count >= 1'000'000) {
        divider = 1'000'000;
        suffix = QLatin1Char('M');
    } else if (count >= 10'000) {
        divider = 1'000;
        suffix = QLatin1Char('K');
    } else {
        return QString::number(count);
    }
    // Divide before multiplying so even an aggregate saturated at uint64 max
    // stays representable. The reference truncates rather than rounds up.
    const auto tenths = count / (divider / 10);
    auto result = QString::number(tenths / 10);
    if (tenths % 10) {
        result += QLatin1Char('.') + QString::number(tenths % 10);
    }
    return result + suffix;
}

QImage with_tray_unread(QImage image,quint64 count,bool muted,bool monochrome,QColor activeColor,QColor mutedColor,QColor textColor) {
    if(image.isNull() || !count) return image;
    const qreal ratio=image.devicePixelRatio(); const qreal side=image.width()/ratio;
    if(side<=0) return image;
    QPainter painter(&image); painter.setRenderHint(QPainter::Antialiasing); painter.setRenderHint(QPainter::TextAntialiasing);
    painter.setBrush(muted ? mutedColor : activeColor); painter.setPen(Qt::NoPen);
    if(monochrome) {
        const qreal unit=side/16.; painter.drawEllipse(QRectF(1.7*unit,10.5*unit,4.4*unit,4.4*unit));
    } else {
        const QString text=count<100 ? QString::number(count) : QString("..%1").arg(count%10);
        const int size=qRound(side),delta=size/(text.size()<2 ? 8 : 16),radius=size/(text.size()<2 ? 4 : 5);
        QFont font("Open Sans"); font.setPixelSize(std::max(1,size/2)); painter.setFont(font); const QFontMetrics metrics(font); const int width=metrics.horizontalAdvance(text);
        painter.drawRoundedRect(QRect(size-width-2*delta,size-metrics.height(),width+2*delta,metrics.height()),radius,radius);
        painter.setPen(textColor); painter.drawText(size-width-delta,size-metrics.height()+metrics.ascent(),text);
    }
    painter.end(); return image;
}

} // namespace desktop_assets
