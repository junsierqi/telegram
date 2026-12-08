#pragma once

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/saved_messages/saved_groups_controller.h"

#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QToolButton>
#include <QWidget>

namespace telegram_like::client::app_desktop {
[[nodiscard]] QString saved_group_title(const backend::SavedMessageGroup& group);

class SavedGroupsPanel final : public QWidget {
public:
    explicit SavedGroupsPanel(QListWidget* rows, QWidget* parent = nullptr);
    void render(const SavedGroupsController& controller);
    QListWidget* rows;
    std::function<void()> close_requested;
    std::function<void()> retry_requested;

private:
    QLabel* subtitle_;
    QLabel* status_;
    QPushButton* retry_;
    QToolButton* close_;
};

class SavedGroupHistoryWidget final : public QWidget {
public:
    explicit SavedGroupHistoryWidget(QWidget* parent = nullptr);
    ~SavedGroupHistoryWidget() override;
    void render(const SavedGroupsController& controller, const std::string& actor, const std::string& scope,
                const QHash<QString, QString>& names, const DesktopBubblePalette& palette,
                const QString& source_label);
    [[nodiscard]] BubbleListView* messages() const { return messages_; }
    [[nodiscard]] const DesktopChatStore& message_store() const { return store_; }
    void set_selection_header(QWidget* header);
    void show_selection_header(bool active);
    std::function<void()> back_requested;
    std::function<void()> retry_requested;
    std::function<void()> older_requested;
    std::function<void(const std::string&)> source_requested;

private:
    DesktopChatStore store_;
    BubbleListView* messages_;
    QWidget* header_ = nullptr;
    QWidget* selection_header_ = nullptr;
    QLabel* title_;
    QLabel* status_;
    QLabel* explanation_;
    QPushButton* open_source_;
    QPushButton* retry_;
    QToolButton* back_;
    std::string group_;
    std::string source_;
    std::string rendered_scope_;
    std::string rendered_actor_;
    std::string rendered_key_;
    bool rendering_ = false;
};
} // namespace telegram_like::client::app_desktop
