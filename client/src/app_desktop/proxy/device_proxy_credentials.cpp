#include "app_desktop/proxy/device_proxy_credentials.h"

#include "app_desktop/desktop_local_passcode.h"
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
#include "app_desktop/desktop_cache_protection.h"
#endif

#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QVariant>

#include <utility>

namespace telegram_like::client::app_desktop::proxy {
namespace {

constexpr auto SettingsKey = "proxy/protected_credential";
constexpr auto Purpose = "desktop-proxy-credential/v1";
constexpr qsizetype MaximumRecordBytes = 64 * 1024;
constexpr qsizetype MaximumPlaintextBytes = 16 * 1024;

struct DecodedRecord {
    bool ok = false;
    ProxyCredentialIdentity identity;
    QString value;
    QByteArray protected_key;
};

bool valid_identity(const ProxyCredentialIdentity& identity) {
    return (identity.type == "socks5" || identity.type == "http" || identity.type == "mtproto")
        && !identity.host.isEmpty() && identity.host.toUtf8().size() <= 255 && identity.port != 0
        && identity.username.toUtf8().size() <= 4096;
}

bool remove_owned_key(QByteArrayView record) {
#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return remove_platform_cache_key(record);
#else
    // Windows protects the key inside the local record; no external credential item exists.
    Q_UNUSED(record);
    return true;
#endif
}

DecodedRecord decode_record(const QByteArray& record) {
    DecodedRecord result;
    if (record.isEmpty() || record.size() > MaximumRecordBytes) {
        return result;
    }
    const auto envelope_document = QJsonDocument::fromJson(record);
    if (!envelope_document.isObject()) {
        return result;
    }
    const auto envelope = envelope_document.object();
    if (envelope.value("version").toInt() != 1 || !envelope.value("key").isString()
        || !envelope.value("cipher").isString()) {
        return result;
    }
    const auto protected_key = QByteArray::fromBase64(envelope.value("key").toString().toLatin1(),
        QByteArray::AbortOnBase64DecodingErrors);
    const auto cipher = QByteArray::fromBase64(envelope.value("cipher").toString().toLatin1(),
        QByteArray::AbortOnBase64DecodingErrors);
    if (protected_key.isEmpty() || cipher.isEmpty()) {
        return result;
    }
    auto key = restore_local_cache_key(protected_key);
    if (key.isEmpty()) {
        return result;
    }
    auto plaintext = open_local_cache(cipher, key);
    clear_local_passcode_key(key);
    if (!plaintext) {
        return result;
    }
    if (plaintext->size() > MaximumPlaintextBytes) {
        clear_local_passcode_key(*plaintext);
        return result;
    }
    const auto document = QJsonDocument::fromJson(*plaintext);
    clear_local_passcode_key(*plaintext);
    if (!document.isObject()) {
        return result;
    }
    const auto object = document.object();
    if (object.value("purpose").toString() != QLatin1String(Purpose)
        || !object.value("type").isString() || !object.value("host").isString()
        || !object.value("username").isString() || !object.value("value").isString()) {
        return result;
    }
    const int port = object.value("port").toInt();
    if (port <= 0 || port > 65535) {
        return result;
    }
    result.identity = proxy_credential_identity(object.value("type").toString(),
        object.value("host").toString(), static_cast<unsigned short>(port),
        object.value("username").toString());
    result.value = object.value("value").toString();
    if (!valid_identity(result.identity) || result.value.toUtf8().size() > 8192) {
        return {};
    }
    result.protected_key = protected_key;
    result.ok = true;
    return result;
}

bool persist(QSettings& settings, const QByteArray& replacement, bool remove) {
    const bool had_previous = settings.contains(QLatin1String(SettingsKey));
    const auto previous = settings.value(QLatin1String(SettingsKey));
    if (remove) {
        settings.remove(QLatin1String(SettingsKey));
    } else {
        settings.setValue(QLatin1String(SettingsKey), replacement);
    }
    settings.sync();
    if (settings.status() == QSettings::NoError) {
        return true;
    }
    // Restore the caller's in-memory view; QSettings retains its atomic-sync error.
    if (had_previous) {
        settings.setValue(QLatin1String(SettingsKey), previous);
    } else {
        settings.remove(QLatin1String(SettingsKey));
    }
    settings.sync();
    return false;
}

} // namespace

ProxyCredentialIdentity proxy_credential_identity(
        QString type, QString host, unsigned short port, QString username) {
    type = type.trimmed().toLower();
    host = host.trimmed().toCaseFolded();
    if (type == "mtproto") {
        username.clear();
    }
    return {std::move(type), std::move(host), port, std::move(username)};
}

ProxyCredentialResult read_proxy_credential(QSettings& settings, const ProxyCredentialIdentity& identity) {
    if (!valid_identity(identity)) {
        return {false, {}, "proxy_credential_identity_invalid"};
    }
    if (!settings.contains(QLatin1String(SettingsKey))) {
        return {false, {}, "proxy_credentials_missing"};
    }
    const auto decoded = decode_record(settings.value(QLatin1String(SettingsKey)).toByteArray());
    if (!decoded.ok) {
        return {false, {}, "proxy_credentials_unavailable"};
    }
    if (decoded.identity != identity) {
        return {false, {}, "proxy_credential_identity_mismatch"};
    }
    return {true, decoded.value, {}};
}

ProxyCredentialResult write_proxy_credential(
        QSettings& settings, const ProxyCredentialIdentity& identity, QStringView value) {
    if (!valid_identity(identity) || value.toUtf8().size() > 8192) {
        return {false, {}, "proxy_credential_identity_invalid"};
    }
    const auto previous_bytes = settings.value(QLatin1String(SettingsKey)).toByteArray();
    const auto previous = decode_record(previous_bytes);
    auto plaintext = QJsonDocument(QJsonObject{
        {"purpose", QLatin1String(Purpose)}, {"type", identity.type}, {"host", identity.host},
        {"port", int(identity.port)}, {"username", identity.username}, {"value", value.toString()},
    }).toJson(QJsonDocument::Compact);
    auto key = create_local_cache_key();
    if (key.isEmpty()) {
        clear_local_passcode_key(plaintext);
        return {false, {}, "proxy_credential_protection_unavailable"};
    }
    const auto protected_key = protect_local_cache_key(key);
    const auto cipher = protected_key.isEmpty() ? QByteArray() : protect_local_cache(plaintext, key);
    clear_local_passcode_key(key);
    clear_local_passcode_key(plaintext);
    if (protected_key.isEmpty() || cipher.isEmpty()) {
        if (!protected_key.isEmpty()) {
            (void)remove_owned_key(protected_key);
        }
        return {false, {}, "proxy_credential_protection_unavailable"};
    }
    const auto record = QJsonDocument(QJsonObject{
        {"version", 1}, {"key", QString::fromLatin1(protected_key.toBase64())},
        {"cipher", QString::fromLatin1(cipher.toBase64())},
    }).toJson(QJsonDocument::Compact);
    if (!persist(settings, record, false)) {
        (void)remove_owned_key(protected_key);
        return {false, {}, "proxy_credential_write_failed"};
    }
    bool cleaned = previous_bytes.isEmpty();
    if (previous.ok) {
        cleaned = remove_owned_key(previous.protected_key);
    }
    return {true, {}, {}, cleaned};
}

ProxyCredentialResult erase_proxy_credential(QSettings& settings) {
    if (!settings.contains(QLatin1String(SettingsKey))) {
        return {true, {}, {}};
    }
    const auto previous_bytes = settings.value(QLatin1String(SettingsKey)).toByteArray();
    const auto previous = decode_record(previous_bytes);
    if (!persist(settings, {}, true)) {
        return {false, {}, "proxy_credential_write_failed"};
    }
    // Never follow an unverified key reference from damaged settings into another feature's key.
    const bool cleaned = previous_bytes.isEmpty() || (previous.ok && remove_owned_key(previous.protected_key));
    return {true, {}, {}, cleaned};
}

} // namespace telegram_like::client::app_desktop::proxy
