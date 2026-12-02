#include "app_desktop/calls/conference_invitation_controller.h"

#include <QApplication>
#include <QPointer>
#include <QTimer>

#include <set>
#include <deque>
#include <map>
#include <thread>

namespace telegram_like::client::app_desktop {

struct ConferenceInvitationController::State {
    ConferenceWindowOptions options;
    std::map<std::string, backend::ConferenceCallInvitation> ringing;
    std::set<std::string> terminal_ids;
    std::deque<std::string> terminal_order;
    QTimer* timer = nullptr;
    bool pending = false;
};

ConferenceInvitationController::ConferenceInvitationController(ConferenceWindowOptions options, QObject* parent)
    : QObject(parent), state_(std::make_unique<State>()) {
    state_->options = std::move(options);
    if (!state_->options.account_valid) {
        state_->options.account_valid = [] { return true; };
    }
    state_->timer = new QTimer(this);
    state_->timer->setInterval(2000);
    connect(state_->timer, &QTimer::timeout, this, [this] { refresh(); });
    if (!state_->options.provider) {
        return;
    }
    state_->timer->start();
    QTimer::singleShot(0, this, [this] { refresh(); });
}

ConferenceInvitationController::~ConferenceInvitationController() = default;

void ConferenceInvitationController::observe(backend::ConferenceCallInvitation invitation) {
    if (!invitation.ok || !state_->options.account_valid()
            || invitation.callee_user_id != state_->options.actor_user_id) {
        return;
    }
    if (invitation.state == "ringing") {
        if (state_->terminal_ids.count(invitation.invitation_id)) {
            return;
        }
        state_->ringing[invitation.invitation_id] = invitation;
    } else {
        state_->ringing.erase(invitation.invitation_id);
        if (state_->terminal_ids.insert(invitation.invitation_id).second) {
            state_->terminal_order.push_back(invitation.invitation_id);
            if (state_->terminal_order.size() > 512) {
                state_->terminal_ids.erase(state_->terminal_order.front());
                state_->terminal_order.pop_front();
            }
        }
    }
    if (changed) {
        changed(invitation);
    }
}

void ConferenceInvitationController::refresh() {
    if (!state_->options.account_valid()) {
        state_->timer->stop();
        return;
    }
    if (state_->pending) {
        return;
    }
    state_->pending = true;
    const auto provider = state_->options.provider;
    const auto known = state_->ringing;
    const QPointer guard(this);
    std::thread([guard, provider, known] {
        auto pending = provider->pending_conference_invitations();
        std::vector<backend::ConferenceCallInvitation> terminal;
        if (pending.ok) {
            std::set<std::string> ringing;
            for (const auto& invitation : pending.invitations) {
                ringing.insert(invitation.invitation_id);
            }
            for (const auto& [id, previous] : known) {
                if (!ringing.count(id)) {
                    auto invitation = provider->get_conference_invitation(id);
                    if (invitation.ok) {
                        terminal.push_back(std::move(invitation));
                    } else if (invitation.error_code == "unknown_call") {
                        auto unavailable = previous;
                        unavailable.state = "canceled";
                        unavailable.detail = "invitation_unavailable";
                        terminal.push_back(std::move(unavailable));
                    }
                }
            }
        }
        QMetaObject::invokeMethod(qApp, [guard, pending = std::move(pending), terminal = std::move(terminal)] {
            if (!guard || !guard->state_->options.account_valid()) {
                return;
            }
            guard->state_->pending = false;
            if (!pending.ok) {
                if (pending.error_code == "unsupported_provider") {
                    guard->state_->timer->stop();
                }
                return;
            }
            for (auto& invitation : pending.invitations) {
                guard->observe(std::move(invitation));
            }
            for (auto& invitation : terminal) {
                guard->observe(std::move(invitation));
            }
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
