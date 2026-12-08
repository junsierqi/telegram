#pragma once

#include "app_desktop/calls/conversation_calls_controller.h"

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QPointer>
#include <QWidget>

class QLabel;
class QListWidget;
class QPushButton;

namespace telegram_like::client::app_desktop {

struct ConversationCallsSectionOptions {
    std::function<void(const std::string&)> open_chat;
    std::function<void(const std::string&)> join;
    std::function<QPixmap(const std::string&, const QString&, int)> avatar;
    std::function<QString(const backend::ConversationCallSummary&)> status;
    QIcon join_icon;
    QColor background{Qt::white};
    QColor text{"#000000"};
    QColor muted{"#999999"};
    QColor hover{"#f1f1f1"};
};

class ConversationCallsSection final : public QWidget {
public:
    ConversationCallsSection(ConversationCallsController* controller,
                             ConversationCallsSectionOptions options, QWidget* parent = nullptr);

private:
    void render();
    QPointer<ConversationCallsController> controller_;
    ConversationCallsSectionOptions options_;
    QListWidget* list_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* retry_ = nullptr;
};

} // namespace telegram_like::client::app_desktop
