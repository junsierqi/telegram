#pragma once

#include "app_desktop/accounts/authentication_controller.h"

#include <QByteArrayView>
#include <QString>
#include <optional>
#include <vector>

namespace telegram_like::client::app_desktop {

struct SavedAccount {
    AccountConnection connection;
    std::string user_id;
    std::string session_id;
    std::string display_name;
    std::string identifier;
    std::string device_id;
};

[[nodiscard]] QString saved_account_key(const SavedAccount& account);

struct SavedAccountCatalogue {
    std::vector<SavedAccount> accounts;
    QString active;
};

class AccountRegistry final {
public:
    explicit AccountRegistry(QString path);
    [[nodiscard]] bool forget_all(QString& error) const;
    [[nodiscard]] std::optional<SavedAccountCatalogue> load(QByteArrayView key, QString& error) const;
    [[nodiscard]] bool save(const SavedAccountCatalogue& catalogue, QByteArrayView key, QString& error) const;

private:
    QString path_;
};

} // namespace telegram_like::client::app_desktop
