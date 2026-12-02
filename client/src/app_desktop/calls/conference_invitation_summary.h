#pragma once

#include "backend/backend_models.h"

#include <QPixmap>
#include <QWidget>

#include <functional>

namespace telegram_like::client::app_desktop {

class ConferenceInvitationSummary final : public QWidget {
public:
    using AvatarProvider = std::function<QPixmap(const std::string&, const QString&, int)>;

    ConferenceInvitationSummary(const backend::ConferenceCallInvitation& invitation,
                                AvatarProvider avatar, QWidget* parent);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void position();
    QString label_;
    std::vector<QPixmap> avatars_;
};

} // namespace telegram_like::client::app_desktop
