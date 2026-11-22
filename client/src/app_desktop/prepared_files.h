#pragma once

#include <QByteArray>
#include <QIODevice>
#include <QString>
#include <memory>
#include <optional>

namespace telegram_like::client::app_desktop {

struct PreparedFileSnapshot;
struct PreparedFileContentResult;

// Copies share immutable backing storage. The last owner removes its temporary
// snapshot; the selected source path is never used again for upload/retry.
class PreparedFileContent {
public:
    PreparedFileContent()=default;
    [[nodiscard]] static PreparedFileContent fromBytes(QByteArray bytes);
    [[nodiscard]] qint64 size() const;
    [[nodiscard]] qint64 memoryUsage() const { return bytes_.size(); }
    [[nodiscard]] QString backingPath() const;
    [[nodiscard]] std::unique_ptr<QIODevice> open(QString* error=nullptr) const;
    [[nodiscard]] QByteArray read(QString* error=nullptr) const;
private:
    friend PreparedFileContentResult prepare_file_content(const QString&,qint64);
    QByteArray bytes_;
    std::shared_ptr<const PreparedFileSnapshot> snapshot_;
};

enum class PreparedFileError { None, Unavailable, Empty, TooLarge, Read, CacheWrite };
struct PreparedFileContentResult {
    std::optional<PreparedFileContent> content;
    PreparedFileError error=PreparedFileError::None;
};

// Small payloads stay implicitly shared in RAM. Larger payloads are copied in
// bounded blocks, rather than keeping every selected raw file in memory.
inline constexpr qint64 kPreparedFileMemoryThreshold=256*1024;
[[nodiscard]] PreparedFileContentResult prepare_file_content(const QString& path,qint64 limit);

} // namespace telegram_like::client::app_desktop
