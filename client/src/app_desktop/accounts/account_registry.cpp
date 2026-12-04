#include "app_desktop/accounts/account_registry.h"

#include "app_desktop/desktop_local_passcode.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <utility>

namespace telegram_like::client::app_desktop {
namespace {
constexpr qsizetype MaximumVaultBytes = 1024 * 1024;
constexpr auto VaultContext = QByteArrayView("Desktop account catalogue\0v1\n", 29);

QString text(const std::string& value) { return QString::fromStdString(value); }

QJsonObject connection_record(const AccountConnection& connection) {
    return {{"provider", text(connection.provider)},
            {"host", text(connection.host)},
            {"port", int(connection.port)},
            {"tls", connection.tls},
            {"insecure_skip_verify", connection.insecure_skip_verify},
            {"server_name", text(connection.server_name)}};
}

QJsonObject account_record(const SavedAccount& account) {
    auto record = connection_record(account.connection);
    record.insert("user_id", text(account.user_id));
    record.insert("session_id", text(account.session_id));
    record.insert("display_name", text(account.display_name));
    record.insert("identifier", text(account.identifier));
    record.insert("device_id", text(account.device_id));
    if (!account.cache_scope.empty()) {
        record.insert("cache_scope", text(account.cache_scope));
    }
    return record;
}

std::optional<SavedAccount> parse_account(const QJsonObject& record) {
    for (const auto* field :
         {"provider", "host", "server_name", "user_id", "session_id", "display_name", "identifier", "device_id"}) {
        if (!record.value(field).isString() || record.value(field).toString().size() > 4096) {
            return std::nullopt;
        }
    }
    const auto port = record.value("port").toInt(-1);
    if (!record.value("port").isDouble() || record.value("port").toDouble() != port || port < 1 || port > 65535 ||
        !record.value("tls").isBool() || !record.value("insecure_skip_verify").isBool()) {
        return std::nullopt;
    }
    SavedAccount account;
    account.connection = {record.value("provider").toString().toStdString(),
                          record.value("host").toString().toStdString(),
                          static_cast<unsigned short>(port),
                          record.value("tls").toBool(),
                          record.value("insecure_skip_verify").toBool(),
                          record.value("server_name").toString().toStdString()};
    account.user_id = record.value("user_id").toString().toStdString();
    account.session_id = record.value("session_id").toString().toStdString();
    account.display_name = record.value("display_name").toString().toStdString();
    account.identifier = record.value("identifier").toString().toStdString();
    account.device_id = record.value("device_id").toString().toStdString();
    if (account.connection.provider != "project" || account.connection.host.empty() || account.user_id.empty() ||
        account.user_id.size() > 256 || account.session_id.empty() || account.session_id.size() > 1024 ||
        account.device_id.empty()) {
        return std::nullopt;
    }
    if (record.contains("cache_scope")) {
        const auto scope = record.value("cache_scope");
        if (!scope.isString() || scope.toString().size() > 16384 ||
            (!scope.toString().isEmpty() && !valid_account_cache_scope(account, scope.toString()))) {
            return std::nullopt;
        }
        account.cache_scope = scope.toString().toStdString();
    }
    return account;
}

std::optional<SavedAccountCatalogue> parse_catalogue(const QJsonObject& document) {
    if (document.value("version").toInt(-1) != 1 || !document.value("accounts").isArray() ||
        !document.value("active").isString()) {
        return std::nullopt;
    }
    const auto records = document.value("accounts").toArray();
    if (records.size() > 16) {
        return std::nullopt;
    }
    SavedAccountCatalogue catalogue;
    catalogue.active = document.value("active").toString();
    QSet<QString> keys;
    for (const auto& record : records) {
        auto account = record.isObject() ? parse_account(record.toObject()) : std::nullopt;
        if (!account || keys.contains(saved_account_key(*account))) {
            return std::nullopt;
        }
        keys.insert(saved_account_key(*account));
        catalogue.accounts.push_back(std::move(*account));
    }
    if (!catalogue.active.isEmpty() && !keys.contains(catalogue.active)) {
        return std::nullopt;
    }
    return catalogue;
}
} // namespace

QString saved_account_key(const SavedAccount& account) {
    auto identity = connection_record(account.connection);
    identity.insert("user_id", text(account.user_id));
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256)
            .toHex());
}

QString account_cache_namespace(const SavedAccount& account) {
    return QStringLiteral("account:") + saved_account_key(account);
}

QString legacy_account_cache_scope(const AccountConnection& connection, const std::string& identifier) {
    const QJsonArray scope{text(connection.provider),
                           connection.tls ? QStringLiteral("tls") : QStringLiteral("tcp"),
                           text(connection.host).trimmed().toLower(),
                           int(connection.port),
                           text(connection.server_name),
                           text(identifier).trimmed()};
    return QString::fromUtf8(QJsonDocument(scope).toJson(QJsonDocument::Compact));
}

bool valid_account_cache_scope(const SavedAccount& account, const QString& scope) {
    if (scope.isEmpty() || scope.size() > 16384 || scope.contains(QChar(u'\0'))) {
        return false;
    }
    if (scope == account_cache_namespace(account)) {
        return true;
    }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(scope.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || !document.isArray()) {
        return false;
    }
    const auto values = document.array();
    if (values.size() != 6 || !values[0].isString() || !values[1].isString() || !values[2].isString() ||
        !values[3].isDouble() || !values[4].isString() || !values[5].isString()) {
        return false;
    }
    return values[0].toString() == text(account.connection.provider) &&
           values[1].toString() == (account.connection.tls ? "tls" : "tcp") &&
           values[2].toString() == text(account.connection.host).trimmed().toLower() &&
           values[3].toDouble() == account.connection.port &&
           values[4].toString() == text(account.connection.server_name);
}

AccountRegistry::AccountRegistry(QString path) : path_(std::move(path)) {}

bool AccountRegistry::forget_all(QString& error) const {
    error.clear();
    const QFileInfo file(path_);
    if (!file.exists() && !file.isSymLink()) {
        return true;
    }
    if (!file.isFile() || file.isSymLink() || !QFile::remove(path_)) {
        error = "Could not clear the saved accounts. Close other applications using the account file and try again.";
        return false;
    }
    return true;
}

std::optional<SavedAccountCatalogue> AccountRegistry::load(QByteArrayView key, QString& error) const {
    error.clear();
    if (!QFileInfo::exists(path_)) {
        return SavedAccountCatalogue{};
    }
    QFile file(path_);
    if (!file.open(QIODevice::ReadOnly) || file.size() > MaximumVaultBytes) {
        error = "Could not read the saved accounts. The existing file was kept.";
        return std::nullopt;
    }
    auto plaintext = open_local_cache(file.read(MaximumVaultBytes + 1), key);
    if (!plaintext || !plaintext->startsWith(VaultContext)) {
        if (plaintext) {
            clear_local_passcode_key(*plaintext);
        }
        error = "Could not unlock the saved accounts. The existing file was kept.";
        return std::nullopt;
    }
    QJsonParseError parse_error;
    const auto document = QJsonDocument::fromJson(plaintext->sliced(VaultContext.size()), &parse_error);
    clear_local_passcode_key(*plaintext);
    auto result = parse_error.error == QJsonParseError::NoError && document.isObject()
                      ? parse_catalogue(document.object())
                      : std::nullopt;
    if (!result) {
        error = "The saved account catalogue is invalid. The existing file was kept.";
    }
    return result;
}

bool AccountRegistry::save(const SavedAccountCatalogue& catalogue, QByteArrayView key, QString& error) const {
    error.clear();
    QJsonArray accounts;
    for (const auto& account : catalogue.accounts) {
        accounts.append(account_record(account));
    }
    const QJsonObject document{{"version", 1}, {"active", catalogue.active}, {"accounts", accounts}};
    if (!parse_catalogue(document)) {
        error = "Could not save an invalid account catalogue.";
        return false;
    }
    auto plaintext = VaultContext.toByteArray() + QJsonDocument(document).toJson(QJsonDocument::Compact);
    const auto sealed = protect_local_cache(plaintext, key);
    clear_local_passcode_key(plaintext);
    if (sealed.isEmpty() || sealed.size() > MaximumVaultBytes || !QDir().mkpath(QFileInfo(path_).absolutePath())) {
        error = "Could not protect the saved accounts. The existing file was kept.";
        return false;
    }
    QSaveFile file(path_);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
        file.write(sealed) != sealed.size() || !file.commit()) {
        error = "Could not save the accounts. The existing file was kept.";
        return false;
    }
    return true;
}

} // namespace telegram_like::client::app_desktop
