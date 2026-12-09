#pragma once

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/history/pinned_messages_controller.h"

#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QToolButton>
#include <QWidget>

#include <functional>

namespace telegram_like::client::app_desktop {

class PinnedMessagesBar final : public QPushButton {
public:
    explicit PinnedMessagesBar(QWidget* parent = nullptr);
    void set_position(int index, int count);
    std::function<void()> action_requested;

protected:
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    QToolButton* action_;
    int index_ {0};
    int count_ {1};
};

class PinnedMessagesView final : public QWidget {
public:
    explicit PinnedMessagesView(QWidget* parent = nullptr);
    void render(const PinnedMessagesController& controller, const PinnedMessagesContext& context,
                const QHash<QString, QString>& names, const DesktopBubblePalette& palette,
                const PinnedMessagesController* search = nullptr);
    [[nodiscard]] BubbleListView* messages() const { return messages_; }
    [[nodiscard]] QListWidget* search_results() const { return results_; }
    [[nodiscard]] const DesktopChatStore& message_store() const { return store_; }
    [[nodiscard]] QString search_text() const { return search_->text(); }
    [[nodiscard]] bool is_searching() const { return searching_; }
    [[nodiscard]] const std::string& sender_id() const { return sender_id_; }
    void set_sender(std::string sender, const QString& label);
    void set_selection_header(QWidget* header);
    void show_selection_header(bool active);
    std::function<void()> back_requested;
    std::function<void()> retry_requested;
    std::function<void()> older_requested;
    std::function<void()> newer_requested;
    std::function<void()> footer_requested;
    std::function<void(const QString&)> search_requested;
    std::function<void()> search_older_requested;
    std::function<void()> search_newer_requested;
    std::function<void()> sender_requested;
    std::function<void()> date_requested;
    std::function<void(const QString&)> search_focus_requested;
    std::function<void(QListWidgetItem*, const backend::SyncedMessage&)> decorate_search_result;

private:
    DesktopChatStore store_;
    QWidget* header_ = nullptr;
    QWidget* selection_header_ = nullptr;
    BubbleListView* messages_;
    QLabel* title_;
    QLabel* status_;
    QLineEdit* search_;
    QToolButton* back_;
    QToolButton* search_button_;
    QPushButton* retry_;
    QPushButton* footer_;
    QWidget* search_footer_;
    QToolButton* sender_;
    QToolButton* date_;
    QToolButton* previous_;
    QToolButton* next_;
    QPushButton* search_count_;
    QListWidget* results_;
    std::vector<backend::SyncedMessage> search_rows_;
    std::string sender_id_;
    std::string search_key_;
    std::string search_message_;
    int search_first_index_ {0};
    int search_total_ {0};
    int search_pending_direction_ {0};
    bool searching_ {false};
    std::string rendered_key_;
    std::string context_key_;
    void set_searching(bool active);
    void step_search(int direction);
    void focus_search(const std::string& message);
    void update_search_navigation();
};

} // namespace telegram_like::client::app_desktop
