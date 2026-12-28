#include "desktop_cache_protection.h"

#include <QCryptographicHash>
#include <QtGlobal>

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <limits>
#include <memory>

#ifdef Q_OS_LINUX
#pragma push_macro("signals")
#undef signals
#include <libsecret/secret.h>
#pragma pop_macro("signals")

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#elif defined(Q_OS_MACOS)
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include <type_traits>
#endif

namespace telegram_like::client::app_desktop {
namespace {

constexpr auto KeyMagic = QByteArrayView("TLCKP\x01", 6);
constexpr auto CacheMagic = QByteArrayView("TLCCP\x01", 6);
constexpr qsizetype KeySize = 32;
constexpr qsizetype NonceSize = 12;
constexpr qsizetype TagSize = 16;
constexpr qsizetype IdentifierSize = 64;

void clear_bytes(QByteArray& bytes) {
    if (!bytes.isEmpty()) {
        OPENSSL_cleanse(bytes.data(), size_t(bytes.size()));
    }
    bytes.clear();
}

QByteArray key_identifier(QByteArrayView key) {
    return QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex();
}

QByteArray record_identifier(QByteArrayView record) {
    if (!record.startsWith(KeyMagic) || record.size() != KeyMagic.size() + IdentifierSize) {
        return {};
    }
    const auto identifier = record.sliced(KeyMagic.size());
    for (const auto value : identifier) {
        if (!((value >= '0' && value <= '9') || (value >= 'a' && value <= 'f'))) {
            return {};
        }
    }
    return identifier.toByteArray();
}

#ifdef Q_OS_LINUX
const SecretSchema CacheKeySchema = [] {
    SecretSchema schema{};
    schema.name = "org.telegramlike.desktop.CacheKey";
    schema.flags = SECRET_SCHEMA_NONE;
    schema.attributes[0] = {"id", SECRET_SCHEMA_ATTRIBUTE_STRING};
    return schema;
}();

class CredentialDeadline {
public:
    CredentialDeadline() : cancellation_(g_cancellable_new()), timer_([this] {
        std::unique_lock lock(mutex_);
        if (!changed_.wait_for(lock, std::chrono::seconds(5), [this] { return finished_; })) {
            g_cancellable_cancel(cancellation_);
        }
    }) {
    }

    ~CredentialDeadline() {
        {
            const std::lock_guard lock(mutex_);
            finished_ = true;
        }
        changed_.notify_one();
        timer_.join();
        g_object_unref(cancellation_);
    }

    GCancellable* get() const {
        return cancellation_;
    }

private:
    GCancellable* cancellation_;
    std::mutex mutex_;
    std::condition_variable changed_;
    bool finished_ = false;
    std::thread timer_;
};

bool write_credential(const QByteArray& identifier, QByteArrayView key) {
    CredentialDeadline deadline;
    auto encoded = QByteArray::fromRawData(key.data(), key.size()).toBase64();
    GError* error = nullptr;
    const auto stored = secret_password_store_sync(&CacheKeySchema, SECRET_COLLECTION_DEFAULT,
        "Telegram-like Desktop device cache", encoded.constData(), deadline.get(), &error,
        "id", identifier.constData(), nullptr);
    clear_bytes(encoded);
    const auto ok = stored && !error;
    if (error) {
        g_error_free(error);
    }
    return ok;
}

QByteArray read_credential(const QByteArray& identifier) {
    CredentialDeadline deadline;
    GError* error = nullptr;
    auto* stored = secret_password_lookup_sync(&CacheKeySchema, deadline.get(), &error,
        "id", identifier.constData(), nullptr);
    QByteArray key;
    if (stored && !error) {
        QByteArray encoded(stored);
        key = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
        clear_bytes(encoded);
    }
    if (stored) {
        secret_password_free(stored);
    }
    if (error) {
        g_error_free(error);
    }
    return key;
}

bool remove_credential(const QByteArray& identifier) {
    CredentialDeadline deadline;
    GError* error = nullptr;
    const auto removed = secret_password_clear_sync(&CacheKeySchema, deadline.get(), &error,
        "id", identifier.constData(), nullptr);
    const auto ok = removed && !error;
    if (error) {
        g_error_free(error);
    }
    return ok;
}
#elif defined(Q_OS_MACOS)
struct CoreFoundationDeleter {
    void operator()(const void* value) const {
        CFRelease(value);
    }
};

template <typename T>
using CoreFoundationPointer = std::unique_ptr<std::remove_pointer_t<T>, CoreFoundationDeleter>;

CoreFoundationPointer<CFMutableDictionaryRef> credential_query(const QByteArray& identifier) {
    CoreFoundationPointer<CFMutableDictionaryRef> query(CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    CoreFoundationPointer<CFStringRef> account(CFStringCreateWithBytes(kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(identifier.constData()), identifier.size(), kCFStringEncodingUTF8, false));
    if (!query || !account) {
        return {};
    }
    CFDictionarySetValue(query.get(), kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(query.get(), kSecAttrService, CFSTR("org.telegramlike.desktop.CacheKey"));
    CFDictionarySetValue(query.get(), kSecAttrAccount, account.get());
    CFDictionarySetValue(query.get(), kSecUseAuthenticationUI, kSecUseAuthenticationUIFail);
    return query;
}

QByteArray read_credential(const QByteArray& identifier) {
    auto query = credential_query(identifier);
    if (!query) {
        return {};
    }
    CFDictionarySetValue(query.get(), kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(query.get(), kSecMatchLimit, kSecMatchLimitOne);
    CFTypeRef result = nullptr;
    const auto status = SecItemCopyMatching(query.get(), &result);
    CoreFoundationPointer<CFTypeRef> value(result);
    if (status != errSecSuccess || !value || CFGetTypeID(value.get()) != CFDataGetTypeID()) {
        return {};
    }
    const auto data = static_cast<CFDataRef>(value.get());
    if (CFDataGetLength(data) != KeySize) {
        return {};
    }
    return QByteArray(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), KeySize);
}

bool write_credential(const QByteArray& identifier, QByteArrayView key) {
    auto query = credential_query(identifier);
    CoreFoundationPointer<CFDataRef> data(CFDataCreate(kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(key.data()), key.size()));
    if (!query || !data) {
        return false;
    }
    CFDictionarySetValue(query.get(), kSecAttrLabel, CFSTR("Telegram-like Desktop device cache"));
    CFDictionarySetValue(query.get(), kSecValueData, data.get());
    const auto status = SecItemAdd(query.get(), nullptr);
    if (status == errSecSuccess) {
        return true;
    }
    if (status == errSecDuplicateItem) {
        auto existing = read_credential(identifier);
        const auto matches = existing == key;
        clear_bytes(existing);
        return matches;
    }
    return false;
}

bool remove_credential(const QByteArray& identifier) {
    auto query = credential_query(identifier);
    return query && SecItemDelete(query.get()) == errSecSuccess;
}
#endif

using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

} // namespace

QByteArray create_platform_cache_key() {
    QByteArray key(KeySize, Qt::Uninitialized);
    if (RAND_bytes(reinterpret_cast<unsigned char*>(key.data()), int(key.size())) != 1) {
        clear_bytes(key);
    }
    return key;
}

QByteArray store_platform_cache_key(QByteArrayView key) {
    if (key.size() != KeySize) {
        return {};
    }
    const auto identifier = key_identifier(key);
    if (!write_credential(identifier, key)) {
        return {};
    }
    return KeyMagic.toByteArray() + identifier;
}

QByteArray load_platform_cache_key(QByteArrayView record) {
    const auto identifier = record_identifier(record);
    if (identifier.isEmpty()) {
        return {};
    }
    auto key = read_credential(identifier);
    if (key.size() != KeySize || key_identifier(key) != identifier) {
        clear_bytes(key);
    }
    return key;
}

bool remove_platform_cache_key(QByteArrayView record) {
    const auto identifier = record_identifier(record);
    return !identifier.isEmpty() && remove_credential(identifier);
}

QByteArray seal_platform_cache(QByteArrayView data, QByteArrayView key) {
    if (key.size() != KeySize || data.empty()
        || data.size() > (std::numeric_limits<int>::max)() - EVP_MAX_BLOCK_LENGTH) {
        return {};
    }
    QByteArray nonce(NonceSize, Qt::Uninitialized);
    if (RAND_bytes(reinterpret_cast<unsigned char*>(nonce.data()), int(nonce.size())) != 1) {
        return {};
    }
    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    QByteArray encrypted(data.size() + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
    int written = 0;
    int final_size = 0;
    QByteArray tag(TagSize, Qt::Uninitialized);
    if (!context
        || EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr,
            reinterpret_cast<const unsigned char*>(key.data()),
            reinterpret_cast<const unsigned char*>(nonce.constData())) != 1
        || EVP_EncryptUpdate(context.get(), nullptr, &written,
            reinterpret_cast<const unsigned char*>(CacheMagic.data()), int(CacheMagic.size())) != 1
        || EVP_EncryptUpdate(context.get(), reinterpret_cast<unsigned char*>(encrypted.data()), &written,
            reinterpret_cast<const unsigned char*>(data.data()), int(data.size())) != 1
        || EVP_EncryptFinal_ex(context.get(), reinterpret_cast<unsigned char*>(encrypted.data()) + written,
            &final_size) != 1
        || EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG, int(tag.size()), tag.data()) != 1) {
        clear_bytes(encrypted);
        return {};
    }
    encrypted.resize(written + final_size);
    return CacheMagic.toByteArray() + nonce + encrypted + tag;
}

std::optional<QByteArray> open_platform_cache(QByteArrayView data, QByteArrayView key) {
    constexpr auto PrefixSize = CacheMagic.size() + NonceSize;
    if (key.size() != KeySize || !data.startsWith(CacheMagic) || data.size() <= PrefixSize + TagSize
        || data.size() > (std::numeric_limits<int>::max)() - EVP_MAX_BLOCK_LENGTH) {
        return std::nullopt;
    }
    const auto nonce = data.sliced(CacheMagic.size(), NonceSize);
    const auto encrypted = data.sliced(PrefixSize, data.size() - PrefixSize - TagSize);
    auto tag = data.last(TagSize).toByteArray();
    CipherContext context(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
    QByteArray plain(encrypted.size() + EVP_MAX_BLOCK_LENGTH, Qt::Uninitialized);
    int written = 0;
    int final_size = 0;
    if (!context
        || EVP_DecryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr,
            reinterpret_cast<const unsigned char*>(key.data()),
            reinterpret_cast<const unsigned char*>(nonce.data())) != 1
        || EVP_DecryptUpdate(context.get(), nullptr, &written,
            reinterpret_cast<const unsigned char*>(CacheMagic.data()), int(CacheMagic.size())) != 1
        || EVP_DecryptUpdate(context.get(), reinterpret_cast<unsigned char*>(plain.data()), &written,
            reinterpret_cast<const unsigned char*>(encrypted.data()), int(encrypted.size())) != 1
        || EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_TAG, int(tag.size()), tag.data()) != 1
        || EVP_DecryptFinal_ex(context.get(), reinterpret_cast<unsigned char*>(plain.data()) + written,
            &final_size) != 1) {
        clear_bytes(plain);
        return std::nullopt;
    }
    plain.resize(written + final_size);
    return plain;
}

} // namespace telegram_like::client::app_desktop
