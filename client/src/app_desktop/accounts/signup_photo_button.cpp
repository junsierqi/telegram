#include "app_desktop/accounts/signup_photo_button.h"
#include "app_desktop/desktop_assets.h"

#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <utility>

namespace telegram_like::client::app_desktop {

SignupPhotoButton::SignupPhotoButton(QColor background, QColor hover, QColor foreground, QWidget* parent)
    : QAbstractButton(parent), background_(std::move(background)), hover_(std::move(hover)),
      foreground_(std::move(foreground)), photo_motion_(this) {
    setFixedSize(72, 72);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName("Choose profile photo");
    setToolTip("Choose Photo");
    photo_motion_.setObjectName("phoneSignupPhotoMotion");
    photo_motion_.setDuration(500);
    connect(&photo_motion_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        progress_ = value.toReal();
        update();
    });
    connect(&photo_motion_, &QVariantAnimation::finished, this, [this] { previous_ = {}; });
}

void SignupPhotoButton::set_photo(QImage image) {
    if (photo_.cacheKey() == image.cacheKey()) {
        return;
    }
    photo_motion_.stop();
    previous_ = photo_;
    photo_ = std::move(image);
    setProperty("signupPhotoSelected", !photo_.isNull());
    progress_ = 0.;
    photo_motion_.setStartValue(0.);
    photo_motion_.setEndValue(1.);
    photo_motion_.start();
    update();
}

const QImage& SignupPhotoButton::photo() const {
    return photo_;
}

void SignupPhotoButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    QPainterPath circle;
    circle.addEllipse(QRectF(rect()));
    painter.setClipPath(circle);
    painter.fillRect(rect(), isDown() || underMouse() ? hover_ : background_);
    const int scale = std::clamp(int(std::ceil(devicePixelRatioF())), 1, 3);
    // This source raster is not a registered semantic icon key.
    const auto suffix = scale == 1 ? QString() : QString("@%1x").arg(scale);
    const QImage encoded(":/native/icons/new_chat_photo" + suffix + ".png");
    auto camera = desktop_assets::native_grayscale_mask(encoded, foreground_);
    camera.setDevicePixelRatio(scale);
    painter.drawImage(QPointF(21, 23), camera);
    const auto draw = [&](const QImage& image, qreal opacity) {
        if (image.isNull() || opacity <= 0.) {
            return;
        }
        const auto side = std::min(image.width(), image.height());
        painter.setOpacity(opacity);
        painter.drawImage(QRectF(rect()), image,
            QRectF((image.width() - side) / 2., (image.height() - side) / 2., side, side));
    };
    draw(previous_, photo_.isNull() ? 1. - progress_ : 1.);
    draw(photo_, progress_);
}

void SignupPhotoButton::keyPressEvent(QKeyEvent* event) {
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !event->isAutoRepeat()) {
        click();
        event->accept();
        return;
    }
    QAbstractButton::keyPressEvent(event);
}

} // namespace telegram_like::client::app_desktop
