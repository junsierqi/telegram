#include "storage/chat_cache.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTemporaryFile>
#include <array>
#include <istream>
#include <ostream>
#include <streambuf>
#include <algorithm>

namespace telegram_like::client::storage {
namespace {
bool text(const QString& value) { return !value.isEmpty() && !value.contains(QChar(u'\0')); }
bool native_path(const QString& value) { return text(value) && !value.startsWith(':') && QDir::isAbsolutePath(value); }
bool occupied(const QString& path) {
    const QFileInfo file(path);
    return file.exists() || file.isSymLink();
}
bool fail(QString* error, const char* value) {
    if (error) {
        *error = QString::fromLatin1(value);
    }
    return false;
}
class CacheOutputBuffer final : public std::streambuf {
    QIODevice& device_;

public:
    explicit CacheOutputBuffer(QIODevice& device) : device_(device) {}
    std::streamsize xsputn(const char* data, std::streamsize count) override {
        if (count <= 0) {
            return 0;
        }
        const auto written = device_.write(data, qint64(count));
        return written < 0 ? 0 : std::streamsize(written);
    }
    int_type overflow(int_type value) override {
        if (traits_type::eq_int_type(value, traits_type::eof())) {
            return traits_type::not_eof(value);
        }
        const char ch = traits_type::to_char_type(value);
        return device_.write(&ch, 1) == 1 ? value : traits_type::eof();
    }
};
class CacheInputBuffer final : public std::streambuf {
    QIODevice& device_;
    std::array<char, 65536> bytes_{};

public:
    bool failed = false;
    explicit CacheInputBuffer(QIODevice& device) : device_(device) {}
    int_type underflow() override {
        if (gptr() && gptr() < egptr()) {
            return traits_type::to_int_type(*gptr());
        }
        const auto count = device_.read(bytes_.data(), qint64(bytes_.size()));
        if (count <= 0) {
            failed = failed || count < 0;
            return traits_type::eof();
        }
        setg(bytes_.data(), bytes_.data(), bytes_.data() + count);
        return traits_type::to_int_type(*gptr());
    }
};
bool decode(chat::ChatStore& store, QIODevice& device, QString* error) {
    auto candidate = store;
    CacheInputBuffer buffer(device);
    std::istream input(&buffer);
    std::string reason;
    if (!candidate.load_from_stream(input, &reason)) {
        if (error) {
            *error = QString::fromStdString(reason);
        }
        return false;
    }
    if (buffer.failed) {
        return fail(error, "cache_read_failed");
    }
    store = std::move(candidate);
    if (error) {
        error->clear();
    }
    return true;
}
} // namespace
CacheLocations cache_locations(const QString& scope, const QString& app_root, const QString& cwd,
                               const std::optional<QString>& base, bool enabled) {
    CacheLocations result;
    if (!enabled || (base && base->isEmpty())) {
        return result;
    }
    if (!text(scope)) {
        result.error = "cache_scope_invalid";
        return result;
    }
    const auto hash = QString::fromLatin1(QCryptographicHash::hash(scope.toUtf8(), QCryptographicHash::Sha256).toHex());
    if (base) {
        if (!text(*base) || base->startsWith(':') || (!QDir::isAbsolutePath(*base) && !native_path(cwd))) {
            result.error = "cache_path_invalid";
            return result;
        }
        const auto filename = *base + '.' + hash + ".json";
        result.path = QDir::cleanPath(QDir::isAbsolutePath(filename) ? filename : QDir(cwd).absoluteFilePath(filename));
        return result;
    }
    if (!native_path(app_root)) {
        result.error = "cache_data_location_unavailable";
        return result;
    }
    result.path = QDir::cleanPath(QDir(app_root).filePath("cache/chat/" + hash + ".json"));
    if (native_path(cwd)) {
        result.legacy = QDir(cwd).filePath(".tmp_app_desktop_cache.json." + hash + ".json");
    }
    return result;
}
bool save_chat_cache(const chat::ChatStore& store, const QString& path, QString* error) {
    if (error) {
        error->clear();
    }
    if (!native_path(path)) {
        return fail(error, "cache_path_invalid");
    }
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return fail(error, "cache_directory_failed");
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(error, "cache_open_for_write_failed");
    }
    CacheOutputBuffer buffer(file);
    std::ostream output(&buffer);
    std::string reason;
    if (!store.save_to_stream(output, &reason)) {
        file.cancelWriting();
        if (error) {
            *error = QString::fromStdString(reason);
        }
        return false;
    }
    output.flush();
    if (!output) {
        file.cancelWriting();
        return fail(error, "cache_write_failed");
    }
    if (!file.commit()) {
        return fail(error, "cache_commit_failed");
    }
    return true;
}
bool save_cache_snapshot(QByteArrayView bytes, const QString& path, QString* error) {
    if (error) {
        error->clear();
    }
    if (!native_path(path)) {
        return fail(error, "cache_path_invalid");
    }
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return fail(error, "cache_directory_failed");
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(error, "cache_open_for_write_failed");
    }
    if (file.write(bytes.data(), bytes.size()) != bytes.size()) {
        file.cancelWriting();
        return fail(error, "cache_write_failed");
    }
    if (!file.commit()) {
        return fail(error, "cache_commit_failed");
    }
    return true;
}

bool load_chat_cache(chat::ChatStore& store, const QString& path, QString* error) {
    if (error) {
        error->clear();
    }
    if (!native_path(path)) {
        return fail(error, "cache_path_invalid");
    }
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) {
        return fail(error, "open_for_read_failed");
    }
    return decode(store, file, error);
}
bool clear_chat_cache(const QString& scope, const QString& path, QString* error) {
    if (!text(scope)) {
        return fail(error, "cache_scope_invalid");
    }
    chat::ChatStore empty;
    empty.set_account_scope(scope.toStdString());
    return save_chat_cache(empty, path, error);
}
LegacyCacheResult import_legacy_cache(const CacheLocations& locations, const QString& scope) {
    return import_legacy_cache(locations, scope, [&scope](QIODevice& stage, QString* error) {
        chat::ChatStore candidate;
        candidate.set_account_scope(scope.toStdString());
        return decode(candidate, stage, error);
    });
}

LegacyCacheResult import_legacy_cache(const CacheLocations& locations, const QString& scope,
                                      const LegacyCacheValidator& validator) {
    if (locations.path.isEmpty() || locations.legacy.isEmpty() || occupied(locations.path)) {
        return {};
    }
    if (!native_path(locations.path) || !native_path(locations.legacy) || !text(scope)) {
        return {LegacyCacheState::Failed, "cache_path_invalid"};
    }
    const QFileInfo before(locations.legacy);
    if (!before.exists() && !before.isSymLink()) {
        return {};
    }
    if (!before.isFile() || before.isSymLink()) {
        return {LegacyCacheState::Failed, "legacy_cache_not_regular"};
    }
    QFile source(locations.legacy);
    if (!source.open(QIODevice::ReadOnly)) {
        return {LegacyCacheState::Failed, "legacy_cache_unreadable"};
    }
    const auto parent = QFileInfo(locations.path).absolutePath();
    if (!QDir().mkpath(parent)) {
        return {LegacyCacheState::Failed, "cache_directory_failed"};
    }
    QTemporaryFile stage(QDir(parent).filePath(".cache-import-XXXXXX"));
    if (!stage.open()) {
        return {LegacyCacheState::Failed, "legacy_cache_stage_failed"};
    }
    (void)stage.fileName(); // Materialize an unnamed Linux temporary file before close/rename.
    std::array<char, 65536> bytes{};
    qint64 remaining = before.size();
    while (remaining > 0) {
        const auto count = source.read(bytes.data(), std::min(remaining, qint64(bytes.size())));
        if (count <= 0 || stage.write(bytes.data(), count) != count) {
            return {LegacyCacheState::Failed, "legacy_cache_copy_failed"};
        }
        remaining -= count;
    }
    const QFileInfo after(locations.legacy);
    if (after.isSymLink() || !after.isFile() || after.size() != before.size() ||
        after.lastModified() != before.lastModified()) {
        return {LegacyCacheState::Failed, "legacy_cache_changed"};
    }
    if (!stage.flush() || !stage.seek(0)) {
        return {LegacyCacheState::Failed, "legacy_cache_stage_failed"};
    }
    if (!validator) {
        return {LegacyCacheState::Failed, "legacy_cache_validator_missing"};
    }
    QString error;
    if (!validator(stage, &error)) {
        return {LegacyCacheState::Failed, error};
    }
    stage.close();
    // Qt6.11 QTemporaryFile::rename is atomic and fails if destination exists.
    if (!stage.rename(locations.path)) {
        return occupied(locations.path) ? LegacyCacheResult{}
                                        : LegacyCacheResult{LegacyCacheState::Failed, "legacy_cache_publish_failed"};
    }
    stage.setAutoRemove(false);
    return {LegacyCacheState::Imported, {}};
}
} // namespace telegram_like::client::storage
