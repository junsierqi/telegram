#include "app_desktop/emoji/native_emoji_status_media.h"

#include "app_desktop/desktop_animation_policy.h"

#include <QDateTime>
#include <QEvent>
#include <QPainter>
#include <QPointer>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QSvgRenderer>
#include <QRadialGradient>
#include <QTimer>
#include <QVariant>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace telegram_like::client::app_desktop {

QImage color_custom_emoji_frame(QImage image, const media::DocumentMedia& document, QColor foreground) {
    if (image.isNull() || !document.sticker || !document.sticker->text_color) {
        return image;
    }
    image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&image);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(image.rect(), foreground);
    return image;
}

QImage collectible_emoji_frame(QImage image, const media::OwnedEmojiStatusCollectible& collectible,
        QColor foreground, qint64 elapsed_ms) {
    if (image.isNull() || !media::valid_emoji_status_collectibles({collectible})) {
        return image;
    }
    const auto original = color_custom_emoji_frame(image, collectible.model.document, foreground);
    image = QImage(original.size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    // Telegram7.4.4 CollectibleEmoji: sixteen outward mini stars,200ms fade,
    // one-to-three-second lifetimes, radial center/edge ink; model painted above.
    static const QByteArray star_svg = R"svg(<svg version="1.1" viewBox="0 0 36 36" xmlns="http://www.w3.org/2000/svg">
<title>ministar</title>
<g fill="none" fill-rule="evenodd">
<path d="m14.079 21.23-8.3538-2.2799c-0.52464-0.14318-0.83388-0.68456-0.69069-1.2092 0.091766-0.33624 0.35445-0.59893 0.69069-0.69069l8.3538-2.2799c0.33624-0.091766 0.59893-0.35445 0.69069-0.69069l2.2799-8.3538c0.14318-0.52464 0.68456-0.83388 1.2092-0.69069 0.33624 0.091766 0.59893 0.35445 0.69069 0.69069l2.2799 8.3538c0.091766 0.33624 0.35445 0.59893 0.69069 0.69069l8.3538 2.2799c0.52464 0.14318 0.83388 0.68456 0.69069 1.2092-0.091766 0.33624-0.35445 0.59893-0.69069 0.69069l-8.3538 2.2799c-0.33624 0.091766-0.59893 0.35445-0.69069 0.69069l-2.2799 8.3538c-0.14318 0.52464-0.68456 0.83388-1.2092 0.69069-0.33624-0.091766-0.59893-0.35445-0.69069-0.69069l-2.2799-8.3538c-0.091766-0.33624-0.35445-0.59893-0.69069-0.69069z" fill="#fff"/>
</g>
</svg>)svg";
    QSvgRenderer star(star_svg);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal side = std::min(image.width(), image.height());
    const QPointF center(image.width() / 2., image.height() / 2.);
    std::uint32_t seed = 2166136261u;
    for (const unsigned char ch : collectible.id) {
        seed = (seed ^ ch) * 16777619u;
    }
    const auto take = [&]() {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return (seed & 0xFFFFFFu) / qreal(0x1000000u);
    };
    for (int index = 0; index != 16; ++index) {
        const qreal lifetime = 1000. + take() * 2000.;
        const qreal age = std::fmod(std::max<qint64>(0, elapsed_ms) + take() * lifetime, lifetime);
        const qreal progress = age / lifetime;
        const qreal angle = take() * 6.283185307179586;
        const qreal radius = (.7 + take() * .3 + progress * take() * .5) * side / 2.;
        const qreal fade = std::clamp(std::min(age, lifetime - age) / 200., 0., 1.);
        const qreal extent = (.1 + take() * .05) * side * fade;
        const QPointF position = center + QPointF(std::cos(angle), std::sin(angle)) * radius;
        star.render(&painter, QRectF(position - QPointF(extent, extent), QSizeF(extent * 2., extent * 2.)));
    }
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    QRadialGradient gradient(center, side / 2.);
    gradient.setColorAt(0., QColor::fromRgb(collectible.center_color));
    gradient.setColorAt(1., QColor::fromRgb(collectible.edge_color));
    painter.fillRect(image.rect(), gradient);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.drawImage(QPoint(), original);
    image.setDevicePixelRatio(original.devicePixelRatio());
    return image;
}

namespace {

class EmojiStatusFlight final : public QWidget {
public:
    EmojiStatusFlight(QWidget* body, QWidget* badge, QImage frame, QRect origin_global,
            std::function<bool()> current, std::optional<EmojiStatusFlightMedia> source)
        : QWidget(body), badge_(badge), frame_(std::move(frame)),
          origin_(body->mapFromGlobal(origin_global.topLeft()), origin_global.size()),
          current_(std::move(current)), source_(std::move(source)), motion_(this), effect_motion_(this) {
        setObjectName("nativeEmojiStatusFlight");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_DeleteOnClose);
        setAttribute(Qt::WA_NoSystemBackground);
        setFocusPolicy(Qt::NoFocus);
        setGeometry(body->rect());
        body->installEventFilter(this);
        badge->installEventFilter(this);
        setProperty("emojiStatusFlightOriginGlobal", origin_global);
        setProperty("emojiStatusFlightImage", frame_);
        motion_.setObjectName("emojiStatusFlightMotion");
        motion_.setNativeCategory(NativeAnimationCategory::EmojiStatus);
        motion_.setDuration(300);
        motion_.setStartValue(0.);
        motion_.setEndValue(1.);
        connect(&motion_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            progress_ = value.toReal();
            if (!active()) {
                retire();
            } else {
                update_frame();
                update();
            }
        });
        connect(&motion_, &QVariantAnimation::finished, this, [this] { begin_effect(); });
        effect_motion_.setObjectName("emojiStatusEffectMotion");
        effect_motion_.setNativeCategory(NativeAnimationCategory::EmojiStatus);
        effect_motion_.setDuration(1400);
        effect_motion_.setStartValue(0.);
        effect_motion_.setEndValue(1400.);
        connect(&effect_motion_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            effect_elapsed_ms_ = value.toReal();
            if (!active()) {
                retire();
            } else {
                update();
            }
        });
        connect(&effect_motion_, &QVariantAnimation::finished, this, [this] {
            minis_done_ = true;
            finish_effect();
        });
        update_frame();
        show();
        raise();
        prepare_effect();
        motion_.start();
    }

    ~EmojiStatusFlight() override {
        retired_ = true;
        current_ = {};
        if (effect_player_) {
            effect_player_->clear();
            delete effect_player_;
        }
    }

    void cancel() {
        retire();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if ((watched == parentWidget() || watched == badge_)
                && (event->type() == QEvent::Hide || event->type() == QEvent::Destroy
                    || event->type() == QEvent::Resize)) {
            retire();
        }
        if (watched == badge_ && event->type() == QEvent::Paint && active() && canonical_matches()) {
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent*) override {
        if (!active()) {
            retire();
            return;
        }
        update_frame();
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto canonical = canonical_frame();
        const auto center = canonical.isNull() ? frame_ : canonical;
        setProperty("emojiStatusCanonicalFrameUsed", !canonical.isNull());
        setProperty("emojiStatusCanonicalDocumentId", canonical.isNull() ? QString()
            : QString::fromStdString(source_->document_id));
        if (!effect_started_) {
            painter.setOpacity(1. - progress_);
            painter.drawImage(frame_rect_, frame_);
            painter.setOpacity(progress_);
            const QSizeF canonical_size((frame_rect_.width() + 16.) * badge_->width() / 32.,
                (frame_rect_.height() + 16.) * badge_->height() / 32.);
            painter.drawImage(QRectF(QRectF(frame_rect_).center()
                - QPointF(canonical_size.width() / 2., canonical_size.height() / 2.), canonical_size), center);
        } else {
            painter.setOpacity(1.);
            if (canonical_matches()) {
                painter.drawImage(QRect(mapFromGlobal(badge_->mapToGlobal(QPoint())), badge_->size()), center);
            }
            const auto middle = frame_rect_.center();
            const QRect effect_rect(frame_rect_.topLeft() - QPoint(24, 24), QSize(64, 64));
            setProperty("emojiStatusGenericEffectRect", effect_rect);
            if (!effect_frame_.isNull()) {
                painter.drawImage(effect_rect, effect_frame_);
            }
            int visible_copies = 0;
            const int custom_size = std::max(badge_->width(), badge_->height());
            for (const auto& copy : copies_) {
                if (effect_elapsed_ms_ >= copy.duration_ms) {
                    continue;
                }
                const double progress = effect_elapsed_ms_ / copy.duration_ms;
                const double scale = copy.scale * std::clamp(std::min(effect_elapsed_ms_ / 200.,
                    (copy.duration_ms - effect_elapsed_ms_) / 200.), 0., 1.);
                if (scale <= 0.) {
                    continue;
                }
                const int side = std::max(1, qRound(custom_size * scale));
                const auto position = middle + QPoint(qRound(copy.x * progress),
                    parabolic_top(0, copy.y, copy.up, progress));
                painter.drawImage(QRect(position - QPoint(side / 2, side / 2), QSize(side, side)), center);
                ++visible_copies;
            }
            setProperty("emojiStatusVisibleMiniCopies", visible_copies);
        }
    }

private:
    bool active() const {
        return !retired_ && isVisible() && parentWidget() && parentWidget()->isVisible()
            && !window()->isMinimized() && badge_ && badge_->isVisible()
            && native_animation_allowed(NativeAnimationCategory::Interface)
            && native_animation_allowed(NativeAnimationCategory::EmojiStatus) && current_ && current_();
    }

    void retire() {
        if (!retired_) {
            retired_ = true;
            motion_.stop();
            effect_motion_.stop();
            if (effect_player_) {
                effect_player_->clear();
            }
            hide();
            if (badge_) {
                badge_->update();
            }
            deleteLater();
        }
    }

    bool canonical_matches() const {
        return badge_ && source_ && badge_->property("emojiStatusDocumentId").toString()
            == QString::fromStdString(source_->document_id);
    }

    QImage canonical_frame() const {
        return canonical_matches() ? qvariant_cast<QImage>(badge_->property("emojiStatusDocumentImage")) : QImage();
    }

    static int parabolic_top(double from, double to, double up, double progress) {
        const double shift = to - from;
        const double top = std::min(0., shift) - up;
        const double ratio = shift ? top / shift : 0.;
        const double root = shift ? std::sqrt(ratio * (ratio - 1.)) : 0.;
        const double apex = !shift ? .5 : shift > 0. ? ratio + root : ratio - root;
        const double a = shift ? shift / (1. - 2. * apex) : -4. * top;
        return qRound(a * progress * progress + (shift - a) * progress + from);
    }

    void prepare_effect() {
        if (!source_ || !source_->generic_effect) {
            return;
        }
        const auto& item = *source_->generic_effect;
        const int side = std::clamp(qRound(64 * devicePixelRatioF()), 1, 512);
        effect_item_ = {item.id, item.attachment_id, item.mime_type, item.document, QSize(side, side)};
        setProperty("emojiStatusGenericEffectId", QString::fromStdString(item.id));
        effect_player_ = new animation::StickerPlayback({
            [this](const auto& scope, const auto& wanted) {
                if (!active()) {
                    retire();
                    return false;
                }
                return source_ && scope == source_->scope && wanted == effect_item_;
            },
            [this](const auto& wanted, QImage image, QString error) {
                if (!active() || wanted != effect_item_) {
                    return;
                }
                effect_frame_ = std::move(image);
                setProperty("emojiStatusGenericEffectLoaded", !effect_frame_.isNull());
                setProperty("emojiStatusGenericEffectError", error);
                if (minis_done_) {
                    finish_effect();
                }
                update();
            },
        }, this, 1);
        effect_player_->setObjectName("emojiStatusGenericEffectPlayback");
        effect_player_->synchronize(source_->scope, {effect_item_}, true, false, false);
    }

    void begin_effect() {
        if (!source_ || !active()) {
            retire();
            return;
        }
        auto* random = QRandomGenerator::global();
        const int size = 48;
        for (auto& copy : copies_) {
            copy.scale = .6 + .3 * random->generateDouble();
            copy.duration_ms = 700 + random->bounded(701);
            const int half = (int(std::ceil(copy.scale * std::max(badge_->width(), badge_->height()))) + 1) / 2;
            copy.up = 12 + random->bounded(std::max(size - half, 13) - 12 + 1);
            copy.x = random->bounded(97) - size;
            copy.y = 36 + random->bounded(13);
        }
        effect_started_ = true;
        setProperty("emojiStatusEffectPhase", true);
        setProperty("emojiStatusMiniCopyCount", int(copies_.size()));
        if (effect_player_) {
            effect_player_->synchronize(source_->scope, {effect_item_}, true, true, false);
        }
        effect_motion_.start();
    }

    void finish_effect() {
        if (!active() || !effect_player_ || effect_player_->terminal(effect_item_)) {
            retire();
        } else {
            update();
        }
    }

    void update_frame() {
        if (!badge_) {
            return;
        }
        // The source centers a32px image, then removes8px from each flight edge.
        const auto corner = mapFromGlobal(badge_->mapToGlobal(QPoint()));
        const QRect target(corner + QPoint((badge_->width() - 32) / 2 + 8,
            (badge_->height() - 32) / 2 + 8), QSize(16, 16));
        const auto interpolate = [this](int from, int to) {
            return qRound(from + (to - from) * progress_);
        };
        frame_rect_ = QRect(interpolate(origin_.x(), target.x()),
            parabolic_top(origin_.y(), target.y(), 50, progress_),
            interpolate(origin_.width(), target.width()), interpolate(origin_.height(), target.height()));
        setProperty("emojiStatusFlightFrameRect", frame_rect_);
        setProperty("emojiStatusFlightTargetRect", target);
    }

    QPointer<QWidget> badge_;
    QImage frame_;
    QRect origin_, frame_rect_;
    std::function<bool()> current_;
    std::optional<EmojiStatusFlightMedia> source_;
    animation::StickerPlayback* effect_player_ = nullptr;
    animation::StickerPlaybackItem effect_item_;
    QImage effect_frame_;
    struct Copy {
        double scale = 0.;
        int duration_ms = 0, x = 0, y = 0, up = 0;
    };
    std::array<Copy, 7> copies_;
    NativeVariantAnimation motion_, effect_motion_;
    qreal progress_ = 0., effect_elapsed_ms_ = 0.;
    bool retired_ = false, effect_started_ = false, minis_done_ = false;
};

class EmojiStatusMedia final : public QObject {
public:
    explicit EmojiStatusMedia(QWidget* owner) : QObject(owner), owner_(owner), timer_(this) {
        setObjectName("nativeEmojiStatusMedia");
        owner->installEventFilter(this);
        timer_.setInterval(100);
        connect(&timer_, &QTimer::timeout, this, [this] { synchronize(); });
        player_ = new animation::StickerPlayback({
            [this](const auto& scope, const auto& item) {
                return active() && visible() && scope == playback_scope_ && item == wanted_;
            },
            [this](const auto& item, QImage image, QString error) {
                if (!active() || item != wanted_ || (image.isNull() && error.isEmpty())) {
                    return;
                }
                frame_ = std::move(image);
                error_ = std::move(error);
                publish(true);
            },
        }, this, 1);
    }

    ~EmojiStatusMedia() override {
        timer_.stop();
        current_ = {};
        present_ = {};
        owner_.clear();
        player_->clear();
        delete player_;
    }

    void configure(animation::StickerPlaybackScope scope, std::optional<media::StickerItem> document,
        long long expires_at_ms, std::function<bool()> current, EmojiStatusFrame present, QSize size,
        std::optional<media::OwnedEmojiStatusCollectible> collectible) {
        size = QSize(std::clamp(size.width(), 1, 256), std::clamp(size.height(), 1, 256));
        if (scope_ != scope || document_ != document || expires_at_ms_ != expires_at_ms || size_ != size
                || collectible_ != collectible) {
            player_->clear();
            frame_ = {};
            error_.clear();
            scope_ = std::move(scope);
            playback_scope_ = scope_;
            playback_scope_.generation = ++generation_;
            document_ = std::move(document);
            collectible_ = std::move(collectible);
            expires_at_ms_ = expires_at_ms;
            size_ = size;
        }
        current_ = std::move(current);
        present_ = std::move(present);
        timer_.setInterval(collectible_ ? 33 : 100);
        if (document_) {
            timer_.start();
        } else {
            timer_.stop();
        }
        synchronize(true);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == owner_ && (event->type() == QEvent::Show || event->type() == QEvent::Hide
                || event->type() == QEvent::Resize || event->type() == QEvent::PaletteChange
                || event->type() == QEvent::StyleChange || event->type() == QEvent::DevicePixelRatioChange)) {
            synchronize(true);
        }
        return QObject::eventFilter(watched, event);
    }

private:
    bool active() const {
        return owner_ && scope_.backend && !scope_.actor.empty() && document_
            && (collectible_ ? (media::valid_emoji_status_collectibles({*collectible_})
                && collectible_->model == *document_)
                : media::valid_sticker_item(*document_, media::StickerSetKind::CustomEmoji))
            && (!expires_at_ms_ || expires_at_ms_ > QDateTime::currentMSecsSinceEpoch())
            && current_ && current_();
    }

    bool visible() const {
        return owner_ && owner_->isVisible() && !owner_->window()->isMinimized();
    }

    void publish(bool force) {
        if (!owner_) {
            return;
        }
        const bool enabled = active();
        const auto ink = owner_->palette().color(QPalette::WindowText);
        const auto key = enabled ? frame_.cacheKey() : 0;
        const auto error = enabled ? error_ : QString();
        const bool stars_active = collectible_ && visible()
            && native_animation_allowed(NativeAnimationCategory::EmojiStatus);
        if (!force && !stars_active && enabled == published_active_ && key == published_key_
                && error == published_error_ && ink == published_ink_) {
            return;
        }
        published_active_ = enabled;
        published_key_ = key;
        published_error_ = error;
        published_ink_ = ink;
        auto image = enabled ? color_custom_emoji_frame(frame_, document_->document, ink) : QImage();
        if (!image.isNull()) {
            if (collectible_) {
                image = collectible_emoji_frame(std::move(image), *collectible_, ink,
                    stars_active ? QDateTime::currentMSecsSinceEpoch() : 0);
            }
            image.setDevicePixelRatio(owner_->devicePixelRatioF());
        }
        owner_->setProperty("emojiStatusCollectibleId", enabled && collectible_
            ? QString::fromStdString(collectible_->id) : QString());
        owner_->setProperty("emojiStatusDocumentActive", enabled);
        owner_->setProperty("emojiStatusDocumentLoaded", !image.isNull());
        owner_->setProperty("emojiStatusDocumentId", enabled ? QString::fromStdString(document_->id) : QString());
        owner_->setProperty("emojiStatusDocumentError", error);
        owner_->setProperty("emojiStatusDocumentImage", QVariant::fromValue(image));
        const auto callback = present_;
        if (callback) {
            callback(std::move(image), error, enabled);
        }
    }

    void synchronize(bool force = false) {
        if (synchronizing_ || !owner_) {
            return;
        }
        synchronizing_ = true;
        const QPointer<EmojiStatusMedia> life(this);
        const auto reset = qScopeGuard([life] {
            if (life) {
                life->synchronizing_ = false;
            }
        });
        if (!active()) {
            player_->clear();
            if (life) {
                frame_ = {};
                error_.clear();
                publish(force);
            }
            return;
        }
        const auto dpr = owner_->devicePixelRatioF();
        wanted_ = {document_->id, document_->attachment_id, document_->mime_type, document_->document,
            QSize(std::clamp(qRound(size_.width() * dpr), 1, 512),
                  std::clamp(qRound(size_.height() * dpr), 1, 512))};
        player_->synchronize(playback_scope_, {wanted_}, visible(),
            native_animation_allowed(NativeAnimationCategory::EmojiStatus), true);
        if (life) {
            publish(force);
        }
    }

    QPointer<QWidget> owner_;
    QTimer timer_;
    animation::StickerPlayback* player_ = nullptr;
    animation::StickerPlaybackScope scope_, playback_scope_;
    animation::StickerPlaybackItem wanted_;
    std::optional<media::StickerItem> document_;
    std::optional<media::OwnedEmojiStatusCollectible> collectible_;
    long long expires_at_ms_ = 0;
    unsigned long long generation_ = 0;
    QSize size_ = QSize(18, 18);
    std::function<bool()> current_;
    EmojiStatusFrame present_;
    QImage frame_;
    QString error_;
    bool synchronizing_ = false, published_active_ = false;
    qint64 published_key_ = -1;
    QString published_error_;
    QColor published_ink_;
};

} // namespace

void start_emoji_status_flight(QWidget* body, QWidget* badge, QImage frame, QRect origin_global,
        std::function<bool()> current, std::optional<EmojiStatusFlightMedia> source) {
    if (!body || !badge || !body->isVisible() || !badge->isVisible() || body->window()->isMinimized()
            || badge->window() != body->window() || frame.isNull() || origin_global.isEmpty()
            || !current || !current() || !native_animation_allowed(NativeAnimationCategory::Interface)
            || !native_animation_allowed(NativeAnimationCategory::EmojiStatus)) {
        return;
    }
    if (source) {
        media::EmojiStatusLists metadata;
        if (source->generic_effect) {
            metadata.generic_effects.push_back(*source->generic_effect);
        }
        if (!source->scope.backend || source->scope.actor.empty() || source->document_id.empty()
                || source->document_id.size() > 512 || source->document_id.find('\0') != std::string::npos
                || !media::valid_emoji_status_lists(metadata)
                || (source->generic_effect && source->generic_effect->id == source->document_id)) {
            return;
        }
    }
    for (auto* widget : body->findChildren<QWidget*>("nativeEmojiStatusFlight", Qt::FindDirectChildrenOnly)) {
        if (auto* old = dynamic_cast<EmojiStatusFlight*>(widget)) {
            old->cancel();
        }
    }
    new EmojiStatusFlight(body, badge, std::move(frame), origin_global, std::move(current), std::move(source));
}

void set_emoji_status_media(QWidget* owner, animation::StickerPlaybackScope scope,
    std::optional<media::StickerItem> document, long long expires_at_ms,
    std::function<bool()> current, EmojiStatusFrame present, QSize logical_size,
    std::optional<media::OwnedEmojiStatusCollectible> collectible) {
    if (!owner) {
        return;
    }
    auto* media = dynamic_cast<EmojiStatusMedia*>(
        owner->findChild<QObject*>("nativeEmojiStatusMedia", Qt::FindDirectChildrenOnly));
    if (!media) {
        media = new EmojiStatusMedia(owner);
    }
    media->configure(std::move(scope), std::move(document), expires_at_ms,
        std::move(current), std::move(present), logical_size, std::move(collectible));
}

} // namespace telegram_like::client::app_desktop
