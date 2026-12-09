#include "app_desktop/history/message_mentions_controller.h"

#include <QPointer>
#include <QVariant>

namespace telegram_like::client::app_desktop {

MessageMentionsController::MessageMentionsController(QObject* parent,
        std::shared_ptr<accounts::AccountSession> session, std::function<void()> settled)
    : QObject(parent), session_(std::move(session)), scope_(session_->store().account_scope()),
      settled_(std::move(settled)), requests_(this) {
    retry_.setSingleShot(true);
    connect(&retry_, &QTimer::timeout, this, [this] { pump(); });
}

MessageMentionsController::~MessageMentionsController() {
    requests_.invalidate();
}

bool MessageMentionsController::observe(const std::string& conversation_id,
        const std::vector<std::string>& identifiers) {
    if (!session_->valid() || scope_ != session_->store().account_scope()
            || !session_->provider()->capabilities().message_mentions
            || conversation_id.empty() || identifiers.empty()
            || (!queued_.contains(conversation_id) && queued_.size() >= 32)) {
        return false;
    }
    auto& queued = queued_[conversation_id];
    for (const auto& id : identifiers) {
        if (!id.empty() && id.size() <= 256 && queued.size() < 100
                && (active_conversation_ != conversation_id || !active_ids_.contains(id))) {
            queued.insert(id);
        }
    }
    if (queued.empty()) {
        queued_.erase(conversation_id);
        return false;
    }
    if (!retry_.isActive()) {
        pump();
    }
    return true;
}

void MessageMentionsController::pump() {
    if (pending_ || queued_.empty() || !session_->owns_identity()
            || session_->store().account_scope() != scope_) {
        return;
    }
    if (!session_->valid()) {
        retry_.start(1000);
        return;
    }
    const auto first = queued_.begin();
    const auto cid = first->first;
    const std::vector<std::string> ids(first->second.begin(), first->second.end());
    active_conversation_ = cid;
    active_ids_ = first->second;
    queued_.erase(first);
    pending_ = true;
    const auto token = requests_.capture();
    const auto session = session_;
    const QPointer<MessageMentionsController> guard(this);
    requests_.run([guard, session, cid, ids, token] {
        backend::MessageMentionsResult result;
        try {
            result = session->provider()->mark_message_mentions_read(cid, ids);
        } catch (...) {
            result.error_code = "transport_error";
        }
        async::QtRequestContext::post(token, [guard, cid, ids, result = std::move(result)] {
            if (!guard) {
                return;
            }
            guard->pending_ = false;
            guard->active_conversation_.clear();
            guard->active_ids_.clear();
            const bool accepted = result.state.conversation_id == cid
                && guard->session_->settle_mentions(guard->scope_, result);
            const bool retry = !accepted && (result.error_code == "transport_error"
                || result.error_code == "timeout" || result.error_code == "unknown"
                || result.error_code == "rate_limited");
            if (retry && guard->session_->owns_identity()) {
                auto& queued = guard->queued_[cid];
                for (const auto& id : ids) {
                    if (queued.size() < 100) {
                        queued.insert(id);
                    }
                }
                guard->retry_.start(1000);
            }
            guard->setProperty("mentionReadError", QString::fromStdString(accepted ? "" : result.error_code));
            if (accepted && guard->settled_) {
                guard->settled_();
            }
            if (guard && !guard->retry_.isActive()) {
                guard->pump();
            }
        });
    });
}

} // namespace telegram_like::client::app_desktop
