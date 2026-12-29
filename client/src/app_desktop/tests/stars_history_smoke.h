#pragma once

#include "backend/chat_backend.h"

#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

class QDialog;

namespace telegram_like::client::app_desktop {

struct StarsHistorySmokeActions {
    std::shared_ptr<backend::ChatBackend> provider;
    QString output;
    std::function<QDialog*()> open;
    std::function<void()> invalidate;
    std::function<void()> restore;
};

class StarsHistorySmokeUrls final : public QObject {
    Q_OBJECT
public:
    QUrl last_url;
    int count = 0;
public slots:
    void receive(const QUrl& url);
};

void verify_stars_history(const StarsHistorySmokeActions& actions);

} // namespace telegram_like::client::app_desktop
