#pragma once

#include "accounts/account_session.h"
#include "async/qt_request_context.h"

#include <QObject>
#include <QTimer>
#include <functional>
#include <map>
#include <set>

namespace telegram_like::client::app_desktop {

class MessageMentionsController final : public QObject {
public:
    MessageMentionsController(QObject* parent, std::shared_ptr<accounts::AccountSession> session,
                              std::function<void()> settled);
    ~MessageMentionsController() override;
    bool observe(const std::string& conversation_id, const std::vector<std::string>& identifiers);
    [[nodiscard]] bool idle() const { return !pending_ && queued_.empty(); }

private:
    void pump();
    std::shared_ptr<accounts::AccountSession> session_;
    std::string scope_;
    std::function<void()> settled_;
    async::QtRequestContext requests_;
    QTimer retry_;
    std::map<std::string, std::set<std::string>> queued_;
    std::string active_conversation_;
    std::set<std::string> active_ids_;
    bool pending_ {false};
};

} // namespace telegram_like::client::app_desktop
