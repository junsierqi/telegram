#include "app_desktop/calls/conversation_calls_section.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace telegram_like::client::app_desktop {

ConversationCallsSection::ConversationCallsSection(ConversationCallsController* controller,
        ConversationCallsSectionOptions options, QWidget* parent)
    : QWidget(parent), controller_(controller), options_(std::move(options)) {
    setObjectName("conversationCallsSection");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    list_ = new QListWidget(this);
    list_->setObjectName("conversationCallsList");
    list_->setFrameShape(QFrame::NoFrame);
    list_->setSelectionMode(QAbstractItemView::NoSelection);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setStyleSheet(QStringLiteral(
        "QListWidget{background:%1;border:0;} QListWidget::item{border:0;} "
        "QListWidget::item:hover{background:%2;} QLabel{background:transparent;} "
        "QToolButton{border:0;background:transparent;} QToolButton:hover{background:%2;border-radius:20px;}")
        .arg(options_.background.name(), options_.hover.name()));
    layout->addWidget(list_);
    status_ = new QLabel(this);
    status_->setObjectName("conversationCallsStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->setContentsMargins(24, 8, 24, 8);
    layout->addWidget(status_);
    retry_ = new QPushButton("Retry", this);
    retry_->setObjectName("conversationCallsRetry");
    retry_->setAutoDefault(false);
    layout->addWidget(retry_, 0, Qt::AlignRight);
    connect(retry_, &QPushButton::clicked, this, [this] {
        if (controller_) {
            controller_->refresh();
            render();
        }
    });
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (options_.open_chat && controller_ && controller_->valid()) {
            options_.open_chat(item->data(Qt::UserRole).toString().toStdString());
        }
    });
    if (controller_) {
        controller_->observe(this, [this] { render(); });
    }
    render();
}

void ConversationCallsSection::render() {
    const bool valid = controller_ && controller_->valid();
    const auto result = valid ? controller_->calls() : backend::ConversationCallsResult{};
    const bool unsupported = result.error_code == "unsupported_provider";
    setVisible(valid && !unsupported && (!result.ok || !result.calls.empty()));
    const int scroll = list_->verticalScrollBar()->value();
    list_->clear();
    for (const auto& call : result.calls) {
        auto* item = new QListWidgetItem(list_);
        const auto id = QString::fromStdString(call.conversation_id);
        const auto title = QString::fromStdString(call.title);
        item->setData(Qt::UserRole, id);
        item->setData(Qt::UserRole + 1, QString::fromStdString(call.conference_id));
        item->setSizeHint(QSize(0, 56));
        auto* row = new QWidget(list_);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(16, 6, 16, 6);
        layout->setSpacing(12);
        auto* avatar = new QLabel(row);
        avatar->setFixedSize(40, 40);
        if (options_.avatar) {
            avatar->setPixmap(options_.avatar(call.conversation_id, title, 40));
        }
        layout->addWidget(avatar);
        auto* labels = new QVBoxLayout();
        labels->setContentsMargins(0, 0, 0, 0);
        labels->setSpacing(2);
        auto* name = new QLabel(title, row);
        name->setTextFormat(Qt::PlainText);
        name->setStyleSheet(QStringLiteral("color:%1;font-weight:600;").arg(options_.text.name()));
        labels->addWidget(name);
        const auto status = options_.status ? options_.status(call)
            : call.peer_kind == "channel" ? QStringLiteral("channel") : QStringLiteral("group");
        auto* subtitle = new QLabel(status, row);
        subtitle->setTextFormat(Qt::PlainText);
        subtitle->setStyleSheet(QStringLiteral("color:%1;").arg(options_.muted.name()));
        labels->addWidget(subtitle);
        layout->addLayout(labels, 1);
        list_->setItemWidget(item, row);
        auto* join = new QToolButton(row);
        join->setObjectName("conversationCallJoin");
        join->setProperty("conversationId", id);
        join->setProperty("conferenceId", QString::fromStdString(call.conference_id));
        join->setIcon(options_.join_icon);
        join->setIconSize(QSize(24, 24));
        join->setFixedSize(40, 40);
        join->setAccessibleName("Join call");
        join->setToolTip("Join call");
        join->setEnabled(!controller_->activating());
        connect(join, &QToolButton::clicked, this, [this, id] {
            if (options_.join && controller_ && controller_->valid()) {
                options_.join(id.toStdString());
            }
        });
        for (auto* child : row->findChildren<QLabel*>()) {
            child->setAttribute(Qt::WA_TransparentForMouseEvents);
        }
        layout->addWidget(join);
    }
    list_->setVisible(!result.calls.empty());
    list_->setFixedHeight(std::min(4, static_cast<int>(result.calls.size())) * 56);
    list_->verticalScrollBar()->setValue(scroll);
    const bool loading = valid && controller_->loading();
    const bool error = valid && !result.ok && !result.error_code.empty() && !unsupported;
    status_->setText(error ? (result.error_message.empty() ? "Could not load active calls."
                                  : QString::fromStdString(result.error_message)) : "Loading active calls...");
    status_->setVisible(error || (!result.ok && !unsupported));
    retry_->setVisible(error);
    retry_->setEnabled(!loading);
}

} // namespace telegram_like::client::app_desktop
