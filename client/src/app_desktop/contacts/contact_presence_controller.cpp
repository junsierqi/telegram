#include "app_desktop/contacts/contact_presence_controller.h"

#include <QCoreApplication>
#include <QLocale>
#include <QSignalBlocker>
#include <QTimeZone>

#include <algorithm>
#include <thread>
#include <unordered_map>

namespace telegram_like::client::app_desktop {
QString contact_presence_text(const backend::PresenceUser& status, const QDateTime& now) {
    using Approximation = backend::PresenceApproximation;
    switch (status.approximation) {
        case Approximation::Recently: return QStringLiteral("last seen recently");
        case Approximation::Week: return QStringLiteral("last seen within a week");
        case Approximation::Month: return QStringLiteral("last seen within a month");
        case Approximation::LongAgo: return QStringLiteral("last seen a long time ago");
        case Approximation::Unknown: break;
    }
    if (status.online) {
        return QStringLiteral("online");
    }
    if (status.last_seen_at_ms <= 0) {
        return QStringLiteral("last seen a long time ago");
    }
    // Telegram744 Data::OnlineText: minutes, hours (<12), then local calendar date.
    const auto elapsed_seconds = std::max(0LL, (now.toMSecsSinceEpoch() - status.last_seen_at_ms) / 1000);
    const auto minutes = elapsed_seconds / 60;
    if (!minutes) {
        return QStringLiteral("last seen just now");
    }
    if (minutes < 60) {
        return minutes == 1 ? QStringLiteral("last seen 1 minute ago")
                            : QStringLiteral("last seen %1 minutes ago").arg(minutes);
    }
    const auto hours = elapsed_seconds / 3600;
    if (hours < 12) {
        return hours == 1 ? QStringLiteral("last seen 1 hour ago")
                          : QStringLiteral("last seen %1 hours ago").arg(hours);
    }
    const auto seen = QDateTime::fromMSecsSinceEpoch(status.last_seen_at_ms, now.timeZone());
    const QLocale locale;
    if (seen.date() == now.date()) {
        return QStringLiteral("last seen today at %1").arg(locale.toString(seen.time(), QLocale::ShortFormat));
    }
    if (seen.date().addDays(1) == now.date()) {
        return QStringLiteral("last seen yesterday at %1").arg(locale.toString(seen.time(), QLocale::ShortFormat));
    }
    return QStringLiteral("last seen %1").arg(locale.toString(seen.date(), QLocale::ShortFormat));
}

long long contact_presence_sort_key(const backend::PresenceUser& status, long long now_ms) {
    // ContactsBoxController uses exact onlineTill; hidden approximations have no timestamp.
    if (status.approximation != backend::PresenceApproximation::Unknown) {
        return 0;
    }
    return status.online ? now_ms + 1 : std::clamp(status.last_seen_at_ms, 0LL, now_ms);
}

ContactPresenceController::ContactPresenceController(QListWidget* list, Context context,
                                                     std::function<bool()> valid,
                                                     std::function<void()> changed)
    : QObject(list), list_(list), context_(std::move(context)), valid_(std::move(valid)),
      changed_(std::move(changed)) {
    timer_.setInterval(15000);
    QObject::connect(&timer_, &QTimer::timeout, this, [this] { request_refresh(); });
}

std::vector<std::string> ContactPresenceController::current_ids() const {
    std::vector<std::string> ids;
    if (list_) {
        for (int index = 0; index < list_->count(); ++index) {
            auto id = list_->item(index)->data(Qt::UserRole).toString().toStdString();
            if (!id.empty()) {
                ids.push_back(std::move(id));
            }
        }
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

void ContactPresenceController::apply(const backend::PresenceResult& result) {
    if (!list_) {
        return;
    }
    std::unordered_map<std::string, backend::PresenceUser> statuses;
    if (result.ok) {
        for (const auto& status : result.users) {
            statuses.emplace(status.user_id, status);
        }
    }
    const auto now = QDateTime::currentDateTime();
    const QSignalBlocker blocker(list_);
    for (int index = 0; index < list_->count(); ++index) {
        auto* item = list_->item(index);
        const auto id = item->data(Qt::UserRole).toString().toStdString();
        if (id.empty()) {
            continue;
        }
        const auto found = statuses.find(id);
        const bool available = found != statuses.end();
        const auto text = available ? contact_presence_text(found->second, now)
                                    : QStringLiteral("last seen unavailable");
        item->setText(item->data(Qt::UserRole + 1).toString() + '\n' + text);
        item->setData(Qt::UserRole + 2, available && found->second.online &&
            found->second.approximation == backend::PresenceApproximation::Unknown);
        item->setData(contact_presence_sort_role,
                      available ? contact_presence_sort_key(found->second, now.toMSecsSinceEpoch()) : 0LL);
    }
    changed_();
}

void ContactPresenceController::request_refresh() {
    if (!list_ || !valid_()) {
        timer_.stop();
        return;
    }
    const auto context = context_();
    const auto ids = current_ids();
    if (!context.provider || context.actor.empty() || ids.empty()) {
        timer_.stop();
        return;
    }
    if (!timer_.isActive()) {
        timer_.start();
    }
    dirty_ = true;
    if (pending_) {
        return;
    }
    pending_ = true;
    dirty_ = false;
    std::thread([guard = QPointer<ContactPresenceController>(this), context, ids] {
        const auto result = context.provider->presence_query(ids);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [guard, context, ids, result] {
            if (!guard) {
                return;
            }
            guard->pending_ = false;
            if (!guard->valid_()) {
                guard->timer_.stop();
                return;
            }
            if (guard->context_() == context && guard->current_ids() == ids) {
                guard->apply(result);
            } else {
                guard->dirty_ = true;
            }
            if (guard && guard->dirty_) {
                guard->request_refresh();
            }
        }, Qt::QueuedConnection);
    }).detach();
}
} // namespace telegram_like::client::app_desktop
