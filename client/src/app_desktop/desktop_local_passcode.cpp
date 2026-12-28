#include "desktop_local_passcode.h"

#if defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
#include "desktop_cache_protection.h"
#endif

#include <QString>
#include <utility>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>

#include <limits>
#endif

namespace telegram_like::client::app_desktop {
namespace {

#ifdef Q_OS_WIN
constexpr auto RecordMagic = QByteArrayView("TLPC\x01", 5);
constexpr auto CacheKeyMagic = QByteArrayView("TLCK\x01", 5);
constexpr auto CacheMagic = QByteArrayView("TLCC\x01", 5);
constexpr auto VerificationText = QByteArrayView("Desktop passcode");
constexpr qsizetype SaltSize = 16;
constexpr qsizetype KeySize = 32;
constexpr ULONGLONG KeyRounds = 600000;

QByteArray derive_key(QStringView passcode, QByteArrayView salt) {
    if (passcode.empty() || passcode.size() > 256 || salt.size() != SaltSize) return {};
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr,
                                                   BCRYPT_ALG_HANDLE_HMAC_FLAG))) return {};
    auto encoded = passcode.toUtf8();
    QByteArray key(KeySize, Qt::Uninitialized);
    const auto status = BCryptDeriveKeyPBKDF2(algorithm, reinterpret_cast<PUCHAR>(encoded.data()), ULONG(encoded.size()),
        reinterpret_cast<PUCHAR>(const_cast<char*>(salt.data())), ULONG(salt.size()), KeyRounds,
        reinterpret_cast<PUCHAR>(key.data()), ULONG(key.size()), 0);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    SecureZeroMemory(encoded.data(), size_t(encoded.size()));
    if (!BCRYPT_SUCCESS(status)) clear_local_passcode_key(key);
    return key;
}

QByteArray random_bytes(qsizetype size) {
    QByteArray result(size, Qt::Uninitialized);
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(result.data()),
                                       ULONG(result.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
        clear_local_passcode_key(result);
    return result;
}

std::optional<QByteArray> protect_bytes(QByteArrayView data, QByteArrayView key, bool encrypt) {
    if ((!key.empty() && key.size() != KeySize) || data.empty()
        || quint64(data.size()) > (std::numeric_limits<DWORD>::max)())
        return std::nullopt;
    DATA_BLOB input{DWORD(data.size()), reinterpret_cast<BYTE*>(const_cast<char*>(data.data()))};
    DATA_BLOB entropy{DWORD(key.size()), reinterpret_cast<BYTE*>(const_cast<char*>(key.data()))};
    auto* optional_entropy = key.empty() ? nullptr : &entropy;
    DATA_BLOB output{};
    const auto ok = encrypt
        ? CryptProtectData(&input, nullptr, optional_entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)
        : CryptUnprotectData(&input, nullptr, optional_entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!ok) return std::nullopt;
    QByteArray bytes(reinterpret_cast<const char*>(output.pbData), output.cbData);
    if (!encrypt) SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return bytes;
}
#endif

} // namespace

bool local_cache_protection_supported() {
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return true;
#else
    return false;
#endif
}

bool local_passcode_supported() {
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

qint64 local_passcode_device_idle_ms() {
#ifdef Q_OS_WIN
    LASTINPUTINFO input{sizeof(LASTINPUTINFO), 0};
    if (GetLastInputInfo(&input)) return qint64(GetTickCount() - input.dwTime);
#endif
    return 0;
}

std::optional<LocalPasscodeSetup> create_local_passcode(QStringView passcode, QByteArrayView existing_cache_key) {
#ifdef Q_OS_WIN
    if (!existing_cache_key.empty() && existing_cache_key.size() != KeySize) return std::nullopt;
    const auto salt = random_bytes(SaltSize);
    auto password_key = derive_key(passcode, salt);
    if (password_key.isEmpty()) return std::nullopt;
    auto key = existing_cache_key.empty() ? random_bytes(KeySize) : existing_cache_key.toByteArray();
    auto proof = key.isEmpty() ? QByteArray() : VerificationText.toByteArray() + key;
    const auto verification = protect_bytes(proof, password_key, true);
    clear_local_passcode_key(proof);
    clear_local_passcode_key(password_key);
    if (!verification) {
        clear_local_passcode_key(key);
        return std::nullopt;
    }
    return LocalPasscodeSetup{RecordMagic.toByteArray() + salt + *verification, std::move(key)};
#else
    Q_UNUSED(passcode);
    Q_UNUSED(existing_cache_key);
    return std::nullopt;
#endif
}

QByteArray unlock_local_passcode(QByteArrayView record, QStringView passcode) {
#ifdef Q_OS_WIN
    const auto prefix_size = RecordMagic.size() + SaltSize;
    if (!record.startsWith(RecordMagic) || record.size() <= prefix_size || record.size() > 4096) return {};
    auto password_key = derive_key(passcode, record.sliced(RecordMagic.size(), SaltSize));
    if (password_key.isEmpty()) return {};
    auto verified = protect_bytes(record.sliced(prefix_size), password_key, false);
    clear_local_passcode_key(password_key);
    if (!verified) return {};
    QByteArray key;
    if (verified->size() == VerificationText.size() + KeySize && verified->startsWith(VerificationText))
        key = QByteArray(verified->constData() + VerificationText.size(), KeySize);
    clear_local_passcode_key(*verified);
    return key;
#else
    Q_UNUSED(record);
    Q_UNUSED(passcode);
    return {};
#endif
}

QByteArray create_local_cache_key() {
#ifdef Q_OS_WIN
    return random_bytes(KeySize);
#elif defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return create_platform_cache_key();
#else
    return {};
#endif
}

QByteArray protect_local_cache_key(QByteArrayView key) {
#ifdef Q_OS_WIN
    if (key.size() != KeySize) return {};
    const auto sealed = protect_bytes(key, {}, true);
    return sealed ? CacheKeyMagic.toByteArray() + *sealed : QByteArray();
#elif defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return store_platform_cache_key(key);
#else
    Q_UNUSED(key);
    return {};
#endif
}

QByteArray restore_local_cache_key(QByteArrayView record) {
#ifdef Q_OS_WIN
    if (!record.startsWith(CacheKeyMagic) || record.size() > 4096) return {};
    auto key = protect_bytes(record.sliced(CacheKeyMagic.size()), {}, false);
    if (key && key->size() == KeySize) return std::move(*key);
    if (key) clear_local_passcode_key(*key);
#elif defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return load_platform_cache_key(record);
#else
    Q_UNUSED(record);
#endif
    return {};
}

QByteArray protect_local_cache(QByteArrayView data, QByteArrayView key) {
#ifdef Q_OS_WIN
    if (key.size() != KeySize) return {};
    const auto protected_data = protect_bytes(data, key, true);
    return protected_data ? CacheMagic.toByteArray() + *protected_data : QByteArray();
#elif defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return seal_platform_cache(data, key);
#else
    Q_UNUSED(data);
    Q_UNUSED(key);
    return {};
#endif
}

std::optional<QByteArray> open_local_cache(QByteArrayView data, QByteArrayView key) {
#ifdef Q_OS_WIN
    if (key.size() == KeySize && data.startsWith(CacheMagic))
        return protect_bytes(data.sliced(CacheMagic.size()), key, false);
#elif defined(Q_OS_LINUX) || defined(Q_OS_MACOS)
    return open_platform_cache(data, key);
#else
    Q_UNUSED(data);
    Q_UNUSED(key);
#endif
    return std::nullopt;
}

void clear_local_passcode_key(QByteArray& key) {
#ifdef Q_OS_WIN
    if (!key.isEmpty()) SecureZeroMemory(key.data(), size_t(key.size()));
#else
    key.fill('\0');
#endif
    key.clear();
}

} // namespace telegram_like::client::app_desktop
