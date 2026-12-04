#include "app_desktop/contacts/contact_updates_controller.h"

#include <QCoreApplication>

#include <algorithm>
#include <thread>

namespace telegram_like::client::app_desktop {
ContactUpdatesController::ContactUpdatesController(QObject* parent, Context context, Apply apply)
    : QObject(parent), context_(std::move(context)), apply_(std::move(apply)) {
    timer_.setInterval(200);
    retry_.setSingleShot(true);
    retry_.setInterval(1500);
    QObject::connect(&timer_, &QTimer::timeout, this, [this] { poll(); });
    QObject::connect(&retry_, &QTimer::timeout, this, [this] { poll(); });
    timer_.start();
}

void ContactUpdatesController::update_context() {
    const auto next = context_();
    if (next == current_) {
        return;
    }
    const bool owner_changed = next.provider != current_.provider || next.actor != current_.actor ||
                               next.scope != current_.scope;
    const bool interrupted = pending_;
    current_ = next;
    ++local_generation_;
    ++request_generation_;
    pending_ = false;
    retry_.stop();
    if (owner_changed) {
        dirty_ = current_.provider && !current_.actor.empty();
        sequence_ = current_.provider ? current_.provider->contacts_change_sequence() : 0;
        if (scope_changed) {
            scope_changed();
        }
    } else {
        dirty_ = dirty_ || interrupted;
    }
}

void ContactUpdatesController::request_refresh() {
    update_context();
    dirty_ = dirty_ || !pending_;
    poll();
}

void ContactUpdatesController::note_local_apply() {
    update_context();
    ++local_generation_;
    if (!pending_ && current_.provider && current_.provider->contacts_change_sequence() == sequence_) {
        dirty_ = false;
    }
}

void ContactUpdatesController::observe(QObject* owner, std::function<bool()> valid, std::function<bool()> ready,
                                       Apply apply) {
    observers_.push_back({owner, std::move(valid), std::move(ready), std::move(apply)});
}

bool ContactUpdatesController::ready() {
    std::erase_if(observers_, [](const Observer& observer) { return !observer.owner || !observer.valid(); });
    return std::all_of(observers_.begin(), observers_.end(), [](const Observer& observer) { return observer.ready(); });
}

void ContactUpdatesController::publish_observers(const Result& result, const ContactUpdateContext& context) {
    const QPointer<ContactUpdatesController> guard(this);
    const auto observers = observers_;
    for (const auto& observer : observers) {
        if (!guard || guard->context_() != context) {
            return;
        }
        if (observer.owner && observer.valid() && observer.ready()) {
            observer.apply(result);
        }
    }
}

void ContactUpdatesController::poll() {
    update_context();
    const bool observers_ready = ready();
    if (!current_.provider || current_.actor.empty() || !observers_ready) {
        return;
    }
    const auto sequence = current_.provider->contacts_change_sequence();
    dirty_ = dirty_ || (!pending_ && sequence != sequence_);
    if (!dirty_ || pending_ || retry_.isActive()) {
        return;
    }
    pending_ = true;
    dirty_ = false;
    const auto context = current_;
    const auto generation = local_generation_;
    const auto request = ++request_generation_;
    std::thread([guard = QPointer<ContactUpdatesController>(this), context, sequence, generation, request] {
        const auto result = context.provider->list_contacts();
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [guard, context, sequence, generation, request, result] {
                if (!guard) {
                    return;
                }
                guard->update_context();
                if (guard->current_ != context || guard->request_generation_ != request) {
                    return;
                }
                guard->pending_ = false;
                if (guard->local_generation_ != generation ||
                    context.provider->contacts_change_sequence() != sequence || !guard->ready()) {
                    guard->dirty_ = true;
                    guard->poll();
                    return;
                }
                if (!result.ok) {
                    guard->dirty_ = true;
                    guard->retry_.start();
                    guard->publish_observers(result, context);
                    return;
                }
                guard->sequence_ = sequence;
                guard->apply_(result);
                if (!guard || guard->context_() != context) {
                    return;
                }
                guard->publish_observers(result, context);
                if (guard) {
                    guard->poll();
                }
            },
            Qt::QueuedConnection);
    }).detach();
}
} // namespace telegram_like::client::app_desktop
