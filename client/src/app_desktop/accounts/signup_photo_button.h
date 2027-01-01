#pragma once

#include "app_desktop/desktop_animation_policy.h"

#include <QAbstractButton>
#include <QColor>
#include <QImage>

namespace telegram_like::client::app_desktop {

class SignupPhotoButton final : public QAbstractButton {
public:
    SignupPhotoButton(QColor background, QColor hover, QColor foreground, QWidget* parent);
    void set_photo(QImage image);
    [[nodiscard]] const QImage& photo() const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    QColor background_, hover_, foreground_;
    QImage photo_, previous_;
    NativeVariantAnimation photo_motion_;
    qreal progress_ = 1.;
};

} // namespace telegram_like::client::app_desktop
