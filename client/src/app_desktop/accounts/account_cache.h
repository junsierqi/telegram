#pragma once

#include "app_desktop/accounts/account_registry.h"
#include "chat/chat_store.h"

#include <QByteArrayView>
#include <QStringList>
#include <optional>

namespace telegram_like::client::app_desktop {

// Call only with the UID and connection accepted by the service. Namespace hints
// and cached data never establish authentication or permissions.
struct AccountCacheRequest {
    AccountConnection connection;
    std::string user_id;
    QString app_data_root;
    QString working_directory;
    std::optional<QString> explicit_base;
    QString preferred_scope;
    QStringList legacy_scopes;
    QByteArrayView key;
    bool enabled = true;
    bool require_protection = true;
};

struct AccountCacheReadResult {
    QString path;
    QString scope;
    QString error;
    std::optional<chat::ChatStore> store;
    bool write_blocked = false;
    bool migrated = false;
};

// Existing canonical data always wins, including empty clear markers and failed
// reads. Legacy sources remain untouched and cannot authorize another actor.
[[nodiscard]] AccountCacheReadResult read_account_cache(const AccountCacheRequest& request);

} // namespace telegram_like::client::app_desktop
