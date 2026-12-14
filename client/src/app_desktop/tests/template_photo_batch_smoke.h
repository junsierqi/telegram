#pragma once

#include <QImage>
#include <QString>
#include <functional>
#include <memory>

class QDialog;
class QWidget;

namespace telegram_like::client::backend {
class ChatBackend;
}

namespace telegram_like::client::app_desktop {

struct TemplatePhotoBatchViewerState {
    QImage image;
    QString message_id;
    int count = 0;
};

struct TemplatePhotoBatchSmokeActions {
    QWidget* host = nullptr;
    QString evidence;
    std::shared_ptr<backend::ChatBackend> service;
    std::function<QDialog*(const QString&, const QString&)> open_template;
    std::function<TemplatePhotoBatchViewerState()> viewer_state;
    std::function<void()> retire_context;
};

void verify_template_photo_batch(const TemplatePhotoBatchSmokeActions& actions);

} // namespace telegram_like::client::app_desktop
