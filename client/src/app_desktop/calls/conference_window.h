#pragma once

#include "backend/chat_backend.h"

#include <QColor>
#include <QIcon>
#include <QMainWindow>
#include <QPixmap>
#include <QString>

#include <functional>
#include <memory>
#include <string>

namespace telegram_like::client::app_desktop {

struct AccountWindowResource;

struct ConferenceWindowOptions {
    std::shared_ptr<backend::ChatBackend> provider;
    std::string actor_user_id;
    std::function<bool()> account_valid;
    std::function<QString(const std::string&)> display_name;
    std::function<QPixmap(const std::string&, const QString&, int)> avatar;
    std::function<QIcon(const QString&, int, const QColor&)> icon;
    QColor background{"#2c333d"};
    QColor text{Qt::white};
    QColor muted{"#91979e"};
    QColor button_background{"#3a424d"};
    QColor leave_background{"#dc5353"};
    bool synthetic_media = false;
    bool conversation_can_manage = false;
    bool synthetic_global_shortcuts = false;
    std::function<void()> prepare_media_capture;
    using CallReplacementOperation = std::function<backend::AckResult()>;
    std::function<CallReplacementOperation()> prepare_call_replacement;
    std::shared_ptr<AccountWindowResource> account_resource;
};

class ConferenceWindow final : public QMainWindow {
public:
    explicit ConferenceWindow(ConferenceWindowOptions options, QWidget* parent = nullptr);
    ~ConferenceWindow() override;

    bool open_conference(backend::ConferenceResult initial, std::string invitation_token = {});
    void refresh();
    void update_invitation(const backend::ConferenceResult& invitation);
    const std::string& conference_id() const;
    ConferenceWindowOptions::CallReplacementOperation prepare_replacement();

    std::function<void(std::string, std::string, long long)> invite_requested;

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace telegram_like::client::app_desktop
