#pragma once

#include "backend/backend_models.h"

#include <QAbstractButton>
#include <QMetaType>
#include <QPixmap>

namespace telegram_like::client::app_desktop {

class PersonalChannelCard final : public QAbstractButton {
public:
    explicit PersonalChannelCard(QWidget* parent = nullptr);
    void set_channel(backend::PersonalChannel channel, QPixmap fallback);
    void set_avatar_photo(QPixmap photo);
    void clear_channel();
    [[nodiscard]] const backend::PersonalChannel& channel() const noexcept { return channel_; }
    [[nodiscard]] bool has_avatar_photo() const noexcept { return avatar_loaded_; }
    [[nodiscard]] QSize sizeHint() const override;

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    backend::PersonalChannel channel_;
    QPixmap avatar_;
    bool avatar_loaded_ = false;
};

} // namespace telegram_like::client::app_desktop

Q_DECLARE_METATYPE(telegram_like::client::backend::PersonalChannel)
