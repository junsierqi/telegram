#include "app_desktop/emoji/native_emoji_status_media.h"

#include "app_desktop/desktop_animation_policy.h"

#include <QDateTime>
#include <QEvent>
#include <QPainter>
#include <QPointer>
#include <QScopeGuard>
#include <QTimer>
#include <QVariant>
#include <QWidget>

#include <algorithm>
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

namespace {

class EmojiStatusFlight final : public QWidget {
public:
    EmojiStatusFlight(QWidget* body, QWidget* badge, QImage frame, QRect origin_global,
            std::function<bool()> current)
        : QWidget(body), badge_(badge), frame_(std::move(frame)),
          origin_(body->mapFromGlobal(origin_global.topLeft()), origin_global.size()),
          current_(std::move(current)), motion_(this) {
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
        connect(&motion_, &QVariantAnimation::finished, this, [this] { retire(); });
        update_frame();
        show();
        raise();
        motion_.start();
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
        painter.drawImage(frame_rect_, frame_);
    }

private:
    bool active() const {
        return !retired_ && parentWidget() && parentWidget()->isVisible()
            && !window()->isMinimized() && badge_ && badge_->isVisible()
            && current_ && current_();
    }

    void retire() {
        if (!retired_) {
            retired_ = true;
            motion_.stop();
            hide();
            deleteLater();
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
        const double shift = target.y() - origin_.y();
        const double top = std::min(0., shift) - 50.;
        const double ratio = shift ? top / shift : 0.;
        const double root = shift ? std::sqrt(ratio * (ratio - 1.)) : 0.;
        const double apex = !shift ? .5 : shift > 0. ? ratio + root : ratio - root;
        const double a = shift ? shift / (1. - 2. * apex) : -4. * top;
        const double b = shift - a;
        const auto interpolate = [this](int from, int to) {
            return qRound(from + (to - from) * progress_);
        };
        frame_rect_ = QRect(interpolate(origin_.x(), target.x()),
            qRound(a * progress_ * progress_ + b * progress_ + origin_.y()),
            interpolate(origin_.width(), target.width()), interpolate(origin_.height(), target.height()));
        setProperty("emojiStatusFlightFrameRect", frame_rect_);
        setProperty("emojiStatusFlightTargetRect", target);
    }

    QPointer<QWidget> badge_;
    QImage frame_;
    QRect origin_, frame_rect_;
    std::function<bool()> current_;
    NativeVariantAnimation motion_;
    qreal progress_ = 0.;
    bool retired_ = false;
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
        long long expires_at_ms, std::function<bool()> current, EmojiStatusFrame present, QSize size) {
        size = QSize(std::clamp(size.width(), 1, 256), std::clamp(size.height(), 1, 256));
        if (scope_ != scope || document_ != document || expires_at_ms_ != expires_at_ms || size_ != size) {
            player_->clear();
            frame_ = {};
            error_.clear();
            scope_ = std::move(scope);
            playback_scope_ = scope_;
            playback_scope_.generation = ++generation_;
            document_ = std::move(document);
            expires_at_ms_ = expires_at_ms;
            size_ = size;
        }
        current_ = std::move(current);
        present_ = std::move(present);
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
            && media::valid_sticker_item(*document_, media::StickerSetKind::CustomEmoji)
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
        if (!force && enabled == published_active_ && key == published_key_
                && error == published_error_ && ink == published_ink_) {
            return;
        }
        published_active_ = enabled;
        published_key_ = key;
        published_error_ = error;
        published_ink_ = ink;
        auto image = enabled ? color_custom_emoji_frame(frame_, document_->document, ink) : QImage();
        if (!image.isNull()) {
            image.setDevicePixelRatio(owner_->devicePixelRatioF());
        }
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
        std::function<bool()> current) {
    if (!body || !badge || !body->isVisible() || !badge->isVisible() || body->window()->isMinimized()
            || badge->window() != body->window() || frame.isNull() || origin_global.isEmpty()
            || !current || !current() || !native_animation_allowed(NativeAnimationCategory::Interface)
            || !native_animation_allowed(NativeAnimationCategory::EmojiStatus)) {
        return;
    }
    for (auto* widget : body->findChildren<QWidget*>("nativeEmojiStatusFlight", Qt::FindDirectChildrenOnly)) {
        if (auto* old = dynamic_cast<EmojiStatusFlight*>(widget)) {
            old->cancel();
        }
    }
    new EmojiStatusFlight(body, badge, std::move(frame), origin_global, std::move(current));
}

void set_emoji_status_media(QWidget* owner, animation::StickerPlaybackScope scope,
    std::optional<media::StickerItem> document, long long expires_at_ms,
    std::function<bool()> current, EmojiStatusFrame present, QSize logical_size) {
    if (!owner) {
        return;
    }
    auto* media = dynamic_cast<EmojiStatusMedia*>(
        owner->findChild<QObject*>("nativeEmojiStatusMedia", Qt::FindDirectChildrenOnly));
    if (!media) {
        media = new EmojiStatusMedia(owner);
    }
    media->configure(std::move(scope), std::move(document), expires_at_ms,
        std::move(current), std::move(present), logical_size);
}

} // namespace telegram_like::client::app_desktop
