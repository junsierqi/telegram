#pragma once

#include "backend/chat_backend.h"

#include <QPointer>
#include <QWidget>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class QLabel;
class QMenu;
class QPushButton;
class QToolButton;

namespace telegram_like::client::app_desktop {

class BusinessBotChatBar final : public QWidget {
public:
    explicit BusinessBotChatBar(QWidget* parent, std::function<void()> manage);
    ~BusinessBotChatBar() override;

    void bind(std::shared_ptr<backend::ChatBackend> provider, std::string actor,
        std::string scope, std::string conversation_id, std::uint64_t generation,
        std::function<bool()> current);
    void refresh();

private:
    [[nodiscard]] bool current(std::uint64_t binding) const;
    void request(const std::optional<backend::BusinessBotChatUpdate>& update = {});
    void mutate(backend::BusinessBotChatAction action);
    void render();
    void show_menu();

    std::function<void()> manage_;
    std::function<bool()> context_current_;
    std::shared_ptr<backend::ChatBackend> provider_;
    backend::PushSubscription subscription_;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    std::string actor_;
    std::string scope_;
    std::string session_;
    std::string conversation_id_;
    std::uint64_t generation_ = 0;
    std::uint64_t binding_ = 0;
    backend::BusinessBotChat snapshot_;
    QLabel* name_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* toggle_ = nullptr;
    QPushButton* retry_ = nullptr;
    QToolButton* settings_ = nullptr;
    QPointer<QMenu> menu_;
    QString error_;
    bool pending_ = false;
    bool refresh_pending_ = false;
    bool uncertain_ = false;
};

} // namespace telegram_like::client::app_desktop
