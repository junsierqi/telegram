#include "app_desktop/calls/conversation_calls_controller.h"

#include <QCoreApplication>
#include <QPointer>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <atomic>
#include <map>
#include <set>
#include <thread>

namespace telegram_like::client::app_desktop {
namespace {

void release_owned(const std::shared_ptr<backend::ChatBackend>& provider, const std::string& session,
                   const backend::ConversationCallResult& result) {
    if (result.call && result.call->local_membership_id && provider->session_id() == session) {
        static_cast<void>(provider->release_conference_membership(
            result.call->conference_id, result.call->local_membership_id));
    }
}

} // namespace

struct ConversationCallsController::State {
    ConversationCallsOptions options;
    std::string actor;
    std::string session;
    std::string selected_id;
    backend::ConversationCallsResult calls;
    std::optional<backend::ConversationCallResult> selected;
    std::map<std::string, std::string> start_keys;
    struct Observer {
        QPointer<QObject> owner;
        std::function<void()> changed;
    };
    std::vector<Observer> observers;
    QTimer* timer = nullptr;
    QTimer* retry = nullptr;
    std::uint64_t sequence = 0;
    bool list_pending = false;
    bool list_dirty = false;
    bool selected_pending = false;
    bool selected_dirty = false;
    bool activating = false;
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
};

ConversationCallsController::ConversationCallsController(ConversationCallsOptions options, QObject* parent)
    : QObject(parent), state_(std::make_unique<State>()) {
    state_->options = std::move(options);
    if (state_->options.provider) {
        state_->actor = state_->options.provider->user_id();
        state_->session = state_->options.provider->session_id();
        state_->sequence = state_->options.provider->conversation_calls_change_sequence();
    }
    setObjectName("conversationCallsController");
    state_->timer = new QTimer(this);
    state_->retry = new QTimer(this);
    state_->retry->setSingleShot(true);
    state_->retry->setInterval(1500);
    connect(state_->retry, &QTimer::timeout, this, [this] { refresh_selected(); });
    state_->timer->setInterval(200);
    connect(state_->timer, &QTimer::timeout, this, [this] {
        if (!valid()) {
            state_->timer->stop();
            state_->retry->stop();
            state_->alive->store(false);
            state_->calls = {};
            state_->selected.reset();
            notify();
            return;
        }
        const auto sequence = state_->options.provider->conversation_calls_change_sequence();
        if (sequence != state_->sequence) {
            state_->sequence = sequence;
            refresh();
        }
    });
    state_->timer->start();
    QTimer::singleShot(0, this, [this] { refresh(); });
}

ConversationCallsController::~ConversationCallsController() {
    state_->alive->store(false);
}

bool ConversationCallsController::valid() const {
    const auto& state = *state_;
    return state.alive->load() && state.options.provider && !state.actor.empty() && !state.session.empty()
        && state.options.provider->user_id() == state.actor && state.options.provider->session_id() == state.session
        && (!state.options.account_valid || state.options.account_valid());
}

void ConversationCallsController::observe(QObject* owner, std::function<void()> changed) {
    state_->observers.push_back({owner, std::move(changed)});
}

void ConversationCallsController::notify() {
    std::erase_if(state_->observers, [](const auto& observer) { return observer.owner.isNull(); });
    const auto observers = state_->observers;
    const QPointer guard(this);
    for (const auto& observer : observers) {
        if (!guard) {
            return;
        }
        if (observer.owner && observer.changed) {
            observer.changed();
        }
    }
}

const backend::ConversationCallsResult& ConversationCallsController::calls() const {
    return state_->calls;
}

const std::optional<backend::ConversationCallResult>& ConversationCallsController::selected() const {
    return state_->selected;
}

bool ConversationCallsController::loading() const {
    return state_->list_pending;
}

bool ConversationCallsController::activating() const {
    return state_->activating;
}

void ConversationCallsController::refresh() {
    if (valid()) {
        refresh_list();
        refresh_selected();
    }
}

void ConversationCallsController::select_conversation(std::string conversation_id) {
    if (state_->selected_id == conversation_id) {
        return;
    }
    state_->selected_id = std::move(conversation_id);
    state_->retry->stop();
    state_->selected.reset();
    refresh_selected();
}

void ConversationCallsController::refresh_list() {
    auto& state = *state_;
    if (!valid()) {
        return;
    }
    if (state.list_pending) {
        state.list_dirty = true;
        return;
    }
    state.list_pending = true;
    state.list_dirty = false;
    const auto provider = state.options.provider;
    const auto session = state.session;
    const auto alive = state.alive;
    const QPointer guard(this);
    std::thread([guard, provider, session, alive] {
        backend::ConversationCallsResult result;
        std::string before;
        std::set<std::string> cursors, conversations;
        do {
            if (!alive->load() || provider->session_id() != session) {
                return;
            }
            auto page = provider->list_conversation_calls(before);
            if (!page.ok) {
                result = std::move(page);
                break;
            }
            bool duplicate = false;
            for (const auto& call : page.calls) {
                duplicate = duplicate || !conversations.insert(call.conversation_id).second;
            }
            before = page.next_before;
            if (duplicate || (!before.empty() && !cursors.insert(before).second)) {
                result = {};
                result.error_code = "bad_response";
                break;
            }
            result.calls.insert(result.calls.end(), page.calls.begin(), page.calls.end());
            result.ok = true;
        } while (!before.empty());
        QMetaObject::invokeMethod(qApp, [guard, result = std::move(result)]() mutable {
            if (!guard || !guard->valid()) {
                return;
            }
            auto& state = *guard->state_;
            state.list_pending = false;
            if (!state.list_dirty) {
                state.calls = std::move(result);
            }
            const bool again = state.list_dirty;
            guard->notify();
            if (guard && again) {
                guard->refresh_list();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void ConversationCallsController::refresh_selected() {
    auto& state = *state_;
    if (!valid()) {
        return;
    }
    if (state.selected_pending) {
        state.selected_dirty = true;
        return;
    }
    if (state.selected_id.empty()) {
        return;
    }
    state.selected_pending = true;
    state.retry->stop();
    state.selected_dirty = false;
    const auto provider = state.options.provider;
    const auto id = state.selected_id;
    const QPointer guard(this);
    std::thread([guard, provider, id] {
        auto result = provider->get_conversation_call(id);
        QMetaObject::invokeMethod(qApp, [guard, id, result = std::move(result)]() mutable {
            if (!guard || !guard->valid()) {
                return;
            }
            auto& state = *guard->state_;
            state.selected_pending = false;
            const bool again = state.selected_dirty || state.selected_id != id;
            if (!again) {
                state.selected = std::move(result);
                const auto& current = *state.selected;
                if (!current.ok && current.error_code != "unsupported_provider"
                        && current.error_code != "conversation_access_denied"
                        && current.error_code != "invalid_conversation_kind"
                        && current.error_code != "invalid_session") {
                    state.retry->start();
                }
            }
            guard->notify();
            if (guard && again) {
                guard->refresh_selected();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void ConversationCallsController::activate(const std::string& conversation_id) {
    if (!valid() || state_->activating || conversation_id.empty()) {
        return;
    }
    state_->activating = true;
    const auto provider = state_->options.provider;
    const QPointer guard(this);
    notify();
    std::thread([guard, provider, conversation_id] {
        auto target = provider->get_conversation_call(conversation_id);
        QMetaObject::invokeMethod(qApp, [guard, target = std::move(target)]() mutable {
            if (guard && guard->valid()) {
                guard->perform_activation(std::move(target));
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void ConversationCallsController::perform_activation(backend::ConversationCallResult target) {
    auto& state = *state_;
    const auto fail = [this](backend::AckResult failure) {
        state_->activating = false;
        const auto callback = state_->options.failed;
        notify();
        if (callback) {
            callback(std::move(failure));
        }
    };
    if (!target.ok) {
        fail({false, target.error_code, target.error_message});
        return;
    }
    const auto id = target.conversation_id;
    auto key = state.start_keys.find(id);
    const bool retry_start = key != state.start_keys.end();
    if (!retry_start && !target.call && !target.can_start) {
        fail({false, "conversation_permission_denied", "Only a chat administrator can start this call."});
        return;
    }
    const bool start = retry_start || !target.call;
    if (start && !retry_start) {
        key = state.start_keys.emplace(id, QUuid::createUuid().toString(QUuid::Id128).toStdString()).first;
    }
    const auto nonce = start ? key->second : std::string();
    const auto conference = target.call ? target.call->conference_id : std::string();
    const auto replace = state.options.prepare_replacement ? state.options.prepare_replacement()
                                                         : ConversationCallsOptions::Replacement{};
    const auto provider = state.options.provider;
    const auto session = state.session;
    const auto alive = state.alive;
    const QPointer guard(this);
    std::thread([guard, provider, session, alive, id, nonce, conference, start, replace] {
        backend::ConversationCallResult result;
        const auto replaced = replace ? replace() : backend::AckResult{true, {}, {}};
        if (!replaced.ok) {
            result.error_code = replaced.error_code;
            result.error_message = replaced.error_message;
        } else if (alive->load() && provider->session_id() == session) {
            result = start ? provider->start_conversation_call(id, nonce)
                           : provider->join_conversation_call(id, conference);
        } else {
            result.error_code = "invalid_session";
        }
        QMetaObject::invokeMethod(qApp, [guard, provider, session, id, start, replace, result = std::move(result)]() mutable {
            static_cast<void>(replace);
            if (!guard || !guard->valid()) {
                std::thread([provider, session, result] { release_owned(provider, session, result); }).detach();
                return;
            }
            auto& state = *guard->state_;
            state.activating = false;
            if (start && (result.ok || result.error_code == "conversation_call_already_active")) {
                state.start_keys.erase(id);
            }
            const auto opened = state.options.opened;
            const auto failed = state.options.failed;
            const bool active = result.ok && result.call && !result.call->ended;
            guard->refresh();
            guard->notify();
            if (active && opened) {
                opened(std::move(result));
            } else if (failed) {
                failed({false, result.ok ? "call_already_terminal" : result.error_code,
                        result.ok ? "The previous call has ended. Start a new call when ready." : result.error_message});
            } else if (active) {
                std::thread([provider, session, result] { release_owned(provider, session, result); }).detach();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace telegram_like::client::app_desktop
