#include "files/prepared_file_content.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <utility>

namespace telegram_like::client::files {

struct PreparedFileSnapshot {
    QString path;
    qint64 length=0;
    ~PreparedFileSnapshot() { if(!path.isEmpty()) QFile::remove(path); }
};

class SnapshotDevice final : public QFile {
public:
    explicit SnapshotDevice(std::shared_ptr<const PreparedFileSnapshot> snapshot)
        :QFile(snapshot->path),snapshot_(std::move(snapshot)) {}
    ~SnapshotDevice() override { close(); }
private:
    std::shared_ptr<const PreparedFileSnapshot> snapshot_;
};

PreparedFileContent PreparedFileContent::fromBytes(QByteArray bytes) { PreparedFileContent result; result.bytes_=std::move(bytes); return result; }
qint64 PreparedFileContent::size() const { return snapshot_ ? snapshot_->length : bytes_.size(); }
QString PreparedFileContent::backingPath() const { return snapshot_ ? snapshot_->path : QString(); }

std::unique_ptr<QIODevice> PreparedFileContent::open(QString* error) const {
    if(error) error->clear();
    if(!snapshot_) {
        auto device=std::make_unique<QBuffer>(); device->setData(bytes_); device->open(QIODevice::ReadOnly); return device;
    }
    auto device=std::make_unique<SnapshotDevice>(snapshot_);
    if(!device->open(QIODevice::ReadOnly) || device->size()!=snapshot_->length) {
        if(error) *error="The prepared file could not be read.";
        return {};
    }
    return device;
}

QByteArray PreparedFileContent::read(QString* error) const {
    auto device=open(error); if(!device) return {};
    const auto result=device->read(size()+1);
    if(result.size()!=size() || (snapshot_ && static_cast<QFile*>(device.get())->error()!=QFileDevice::NoError)) {
        if(error) *error="The prepared file could not be read.";
        return {};
    }
    return result;
}

PreparedFileContentResult prepare_file_content(const QString& path,qint64 limit) {
    using Error=PreparedFileError;
    const auto fail=[](Error error) { return PreparedFileContentResult{std::nullopt,error}; };
    if(!QFileInfo(path).isFile()) return fail(Error::Unavailable);
    QFile source(path); if(!source.open(QIODevice::ReadOnly)) return fail(Error::Unavailable);
    const auto expected=source.size();
    if(expected<=0) return fail(Error::Empty);
    if(expected>limit) return fail(Error::TooLarge);
    PreparedFileContent content;
    if(expected<=kPreparedFileMemoryThreshold) {
        content.bytes_=source.read(expected+1);
        if(content.bytes_.size()>limit) return fail(Error::TooLarge);
        if(source.error()!=QFileDevice::NoError || content.bytes_.size()!=expected) return fail(Error::Read);
        return {std::move(content),Error::None};
    }
    QTemporaryFile cache(QDir::tempPath()+"/telegram-prepared-XXXXXX");
    if(!cache.open()) return fail(Error::CacheWrite);
    qint64 copied=0;
    while(!source.atEnd()) {
        const auto block=source.read(64*1024);
        if(source.error()!=QFileDevice::NoError || block.isEmpty()) return fail(Error::Read);
        copied+=block.size(); if(copied>limit) return fail(Error::TooLarge);
        if(cache.write(block)!=block.size()) return fail(Error::CacheWrite);
    }
    if(copied!=expected) return fail(Error::Read);
    if(!cache.flush()) return fail(Error::CacheWrite);
    auto snapshot=std::make_shared<PreparedFileSnapshot>(); snapshot->path=cache.fileName(); snapshot->length=copied;
    cache.setAutoRemove(false); cache.close(); content.snapshot_=std::move(snapshot);
    return {std::move(content),Error::None};
}

} // namespace telegram_like::client::files
