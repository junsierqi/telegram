#pragma once

#include "app_desktop/contacts/contact_updates_controller.h"

#include <QDateTime>
#include <QListWidget>

namespace telegram_like::client::app_desktop {
inline constexpr int contact_presence_sort_role = Qt::UserRole + 50;

[[nodiscard]] QString contact_presence_text(const backend::PresenceUser& status, const QDateTime& now);
[[nodiscard]] long long contact_presence_sort_key(const backend::PresenceUser& status, long long now_ms);

class ContactPresenceController final : public QObject {
public:
    using Context = ContactUpdatesController::Context;
    ContactPresenceController(QListWidget* list, Context context, std::function<bool()> valid,
                              std::function<void()> changed);
    void request_refresh();

private:
    [[nodiscard]] std::vector<std::string> current_ids() const;
    void apply(const backend::PresenceResult& result);

    QPointer<QListWidget> list_;
    Context context_;
    std::function<bool()> valid_;
    std::function<void()> changed_;
    QTimer timer_;
    bool pending_ = false;
    bool dirty_ = false;
};
} // namespace telegram_like::client::app_desktop
