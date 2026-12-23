#include "prepared_archive.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QMap>
#include <QSet>
#include <QScopeGuard>
#include <QTemporaryFile>
#include <zlib.h>
#include <algorithm>
#include <limits>

namespace telegram_like::client::app_desktop {
namespace {

constexpr qint64 kChunk=1024*1024;
void u16(QByteArray& data,quint16 value) { data.append(char(value)); data.append(char(value>>8)); }
void u32(QByteArray& data,quint32 value) { u16(data,quint16(value)); u16(data,quint16(value>>16)); }
bool stored_name(const QString& name) {
    static const QStringList extensions={"3gp","7z","aac","apk","avi","avif","bz2","cab","docx","epub","flac","flv","gif","gz","heic","heif","jar","jpeg","jpg","jxl","m4a","m4v","mkv","mov","mp3","mp4","odp","ods","odt","oga","ogg","opus","png","pptx","rar","tgz","webm","webp","wma","wmv","xlsx","xz","zip","zst"};
    const int dot=int(name.lastIndexOf('.')); return dot>0 && extensions.contains(name.mid(dot+1).toLower());
}
struct DirectoryEntry { QByteArray name; quint16 method,time,date; quint32 crc,size,compressed,offset; bool directory=false; };
bool safe_folder_name(QString name,bool directory) {
    if(name.contains(QChar(0)) || name.contains(QChar(92)) || name.contains(':') || name.startsWith('/')) return false;
    if(directory) { if(!name.endsWith('/')) return false; name.chop(1); }
    for(const auto& component:name.split('/')) if(component.isEmpty() || component=="." || component=="..") return false;
    return true;
}
struct Writer {
    QTemporaryFile& file; qint64 limit; PreparedArchiveError error=PreparedArchiveError::None;
    bool append(const QByteArray& bytes) {
        if(bytes.size()>limit-file.pos()) { error=PreparedArchiveError::TooLarge; return false; }
        if(file.write(bytes)!=bytes.size()) { error=PreparedArchiveError::Write; return false; } return true;
    }
};

} // namespace

QString prepared_archive_deduplicated_name(QMap<QString,int>& counts,const QString& name) {
    if(++counts[name.toLower()]==1) return name;
    const auto dot=name.lastIndexOf('.');
    while(true) {
        const auto suffix=QString(" (%1)").arg(counts[name.toLower()]);
        const auto result=dot>0 ? name.left(dot)+suffix+name.mid(dot) : name+suffix;
        if(++counts[result.toLower()]==1) return result;
        ++counts[name.toLower()];
    }
}

PreparedArchiveResult prepare_archive_content(const std::vector<PreparedArchiveEntry>& entries,qint64 limit,const std::function<bool(qint64,qint64)>& progress,PreparedArchiveMode mode) {
    const auto fail=[](PreparedArchiveError error) { return PreparedArchiveResult{std::nullopt,error}; };
    const bool folder=mode==PreparedArchiveMode::Folder;
    if((entries.empty() && !folder) || entries.size()>65535 || limit<=0) return fail(PreparedArchiveError::InvalidEntry);
    limit=std::min(limit,qint64(std::numeric_limits<quint32>::max()));
    qint64 total=0;
    QSet<QString> folderNames;
    for(const auto& entry:entries) {
        const auto& name=entry.name;
        if((folder ? !safe_folder_name(name,entry.directory) || folderNames.contains(name) : name.isEmpty() || name=="." || name==".." || name.contains('/') || name.contains(QChar(92)) || name.contains(QChar(0)) || entry.directory)
            || name.toUtf8().size()>65535 || entry.content.size()<0 || (entry.directory && entry.content.size()!=0) || entry.content.size()>std::numeric_limits<quint32>::max() || total>std::numeric_limits<qint64>::max()-entry.content.size()) return fail(PreparedArchiveError::InvalidEntry);
        if(folder) folderNames.insert(name);
        total+=entry.content.size();
    }
    qint64 done=0;
    const auto proceed=[&] { return !progress || progress(done,total); };
    if(!proceed()) return fail(PreparedArchiveError::Cancelled);
    QTemporaryFile temporary; if(!temporary.open()) return fail(PreparedArchiveError::Write);
    Writer writer{temporary,limit}; std::vector<DirectoryEntry> directory; QMap<QString,int> counts;
    QByteArray input(kChunk,Qt::Uninitialized),output(kChunk,Qt::Uninitialized);
    for(const auto& entry:entries) {
        if(!proceed()) return fail(PreparedArchiveError::Cancelled);
        auto device=entry.content.open(); if(!device) return fail(PreparedArchiveError::Read);
        DirectoryEntry record{}; record.name=(folder?entry.name:prepared_archive_deduplicated_name(counts,entry.name)).toUtf8(); record.directory=entry.directory;
        if(record.name.size()>65535) return fail(PreparedArchiveError::InvalidEntry);
        record.method=entry.directory || stored_name(entry.name)?0:8; record.size=quint32(entry.content.size()); record.offset=quint32(temporary.pos());
        const auto modified=QDateTime::fromMSecsSinceEpoch(entry.modified_ms); auto date=modified.isValid()?modified.date():QDate(1980,1,1); const auto time=modified.isValid()?modified.time():QTime(0,0);
        if(date.year()<1980 || date.year()>2107) date=QDate(std::clamp(date.year(),1980,2107),1,1);
        record.date=quint16(((date.year()-1980)<<9)|(date.month()<<5)|date.day()); record.time=quint16((time.hour()<<11)|(time.minute()<<5)|(time.second()/2));
        QByteArray header; u32(header,0x04034b50); u16(header,20); u16(header,0x0808); u16(header,record.method); u16(header,record.time); u16(header,record.date); u32(header,0); u32(header,0); u32(header,0); u16(header,quint16(record.name.size())); u16(header,0); header+=record.name;
        if(!writer.append(header)) return fail(writer.error);
        const qint64 start=temporary.pos(); qint64 consumed=0; auto crc=crc32(0,nullptr,0); z_stream stream{};
        if(record.method && deflateInit2(&stream,Z_DEFAULT_COMPRESSION,Z_DEFLATED,-MAX_WBITS,8,Z_DEFAULT_STRATEGY)!=Z_OK) return fail(PreparedArchiveError::Compression);
        const auto close=qScopeGuard([&] { if(record.method) deflateEnd(&stream); });
        while(consumed<entry.content.size()) {
            if(!proceed()) return fail(PreparedArchiveError::Cancelled);
            const auto read=device->read(input.data(),std::min(kChunk,entry.content.size()-consumed)); if(read<=0) return fail(PreparedArchiveError::Read);
            crc=crc32(crc,reinterpret_cast<const Bytef*>(input.constData()),uInt(read)); consumed+=read; done+=read;
            if(!record.method) { if(!writer.append(QByteArray::fromRawData(input.constData(),qsizetype(read)))) return fail(writer.error); }
            else {
                stream.next_in=reinterpret_cast<Bytef*>(input.data()); stream.avail_in=uInt(read);
                while(stream.avail_in) {
                    stream.next_out=reinterpret_cast<Bytef*>(output.data()); stream.avail_out=uInt(output.size());
                    if(deflate(&stream,Z_NO_FLUSH)!=Z_OK) return fail(PreparedArchiveError::Compression);
                    if(!writer.append(QByteArray::fromRawData(output.constData(),output.size()-stream.avail_out))) return fail(writer.error);
                }
            }
        }
        if(device->read(input.data(),1)!=0) return fail(PreparedArchiveError::Read);
        if(record.method) {
            int status=Z_OK;
            while(status!=Z_STREAM_END) {
                if(!proceed()) return fail(PreparedArchiveError::Cancelled);
                stream.next_out=reinterpret_cast<Bytef*>(output.data()); stream.avail_out=uInt(output.size()); status=deflate(&stream,Z_FINISH);
                if(status!=Z_OK && status!=Z_STREAM_END) return fail(PreparedArchiveError::Compression);
                if(!writer.append(QByteArray::fromRawData(output.constData(),output.size()-stream.avail_out))) return fail(writer.error);
            }
        }
        record.crc=quint32(crc); record.compressed=quint32(temporary.pos()-start);
        QByteArray descriptor; u32(descriptor,0x08074b50); u32(descriptor,record.crc); u32(descriptor,record.compressed); u32(descriptor,record.size);
        if(!writer.append(descriptor)) return fail(writer.error); directory.push_back(std::move(record));
    }
    const auto centralOffset=quint32(temporary.pos());
    for(const auto& record:directory) {
        if(!proceed()) return fail(PreparedArchiveError::Cancelled);
        QByteArray header; u32(header,0x02014b50); u16(header,20); u16(header,20); u16(header,0x0808); u16(header,record.method); u16(header,record.time); u16(header,record.date); u32(header,record.crc); u32(header,record.compressed); u32(header,record.size); u16(header,quint16(record.name.size())); u16(header,0); u16(header,0); u16(header,0); u16(header,0); u32(header,record.directory?0x10:0); u32(header,record.offset); header+=record.name;
        if(!writer.append(header)) return fail(writer.error);
    }
    const auto centralSize=quint32(temporary.pos()-centralOffset); QByteArray end;
    u32(end,0x06054b50); u16(end,0); u16(end,0); u16(end,quint16(directory.size())); u16(end,quint16(directory.size())); u32(end,centralSize); u32(end,centralOffset); u16(end,0);
    if(!writer.append(end)) return fail(writer.error);
    if(!temporary.flush()) return fail(PreparedArchiveError::Write);
    if(!proceed()) return fail(PreparedArchiveError::Cancelled);
    auto cached=::telegram_like::client::files::prepare_file_content(temporary.fileName(),limit); if(!cached.content) return fail(cached.error==::telegram_like::client::files::PreparedFileError::TooLarge?PreparedArchiveError::TooLarge:PreparedArchiveError::Write);
    if(!proceed()) return fail(PreparedArchiveError::Cancelled);
    return {std::move(cached.content),PreparedArchiveError::None};
}

QStringList prepared_folder_media_paths(const QString& path) {
    QStringList result;
    const QDir folder(path);
    for(const auto& info:folder.entryInfoList(QDir::Files,QDir::Name)) result.push_back(info.absoluteFilePath());
    for(const auto& child:folder.entryInfoList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name))
        for(const auto& info:QDir(child.absoluteFilePath()).entryInfoList(QDir::Files,QDir::Name)) result.push_back(info.absoluteFilePath());
    return result;
}

PreparedFolderResult prepare_folder_archive(const QString& path,qint64 limit,const std::function<bool(qint64,qint64)>& progress) {
    PreparedFolderResult result;
    const auto fail=[&](PreparedArchiveError error) { result.archive={std::nullopt,error}; result.files.clear(); return std::move(result); };
    const QFileInfo rootInfo(path);
    if(!rootInfo.isDir() || !rootInfo.isReadable() || limit<=0) return fail(PreparedArchiveError::InvalidEntry);
    const auto folder=rootInfo.absoluteFilePath(); auto root=QDir(folder).dirName(); if(root.isEmpty()) root="Archive";
    if(!safe_folder_name(root,false) || root.contains('/')) return fail(PreparedArchiveError::InvalidEntry);
    result.name=root+".zip";
    std::vector<PreparedArchiveEntry> entries;
    QDirIterator walk(folder,QDir::Files|QDir::Dirs|QDir::NoDotAndDotDot|QDir::Hidden,QDirIterator::Subdirectories);
    while(walk.hasNext()) {
        if(progress && !progress(0,0)) return fail(PreparedArchiveError::Cancelled);
        walk.next(); const auto info=walk.fileInfo();
        if(info.isSymLink()) continue;
        const auto relative=QDir(folder).relativeFilePath(info.absoluteFilePath());
        if(!safe_folder_name(relative,false)) return fail(PreparedArchiveError::InvalidEntry);
        const auto name=root+'/'+relative;
        if(info.isDir()) entries.push_back({name+'/',::telegram_like::client::files::PreparedFileContent::fromBytes({}),info.lastModified().toMSecsSinceEpoch(),true});
        else if(info.isFile()) {
            if(!info.isReadable()) return fail(PreparedArchiveError::Read);
            const bool hidden = QFileInfo(info.absoluteFilePath()).isHidden();
            ::telegram_like::client::files::PreparedFileContent content;
            if(info.size()==0) content=::telegram_like::client::files::PreparedFileContent::fromBytes({});
            else {
                auto cached=::telegram_like::client::files::prepare_file_content(info.absoluteFilePath(),limit);
                if(!cached.content) return fail(cached.error==::telegram_like::client::files::PreparedFileError::TooLarge?PreparedArchiveError::TooLarge:PreparedArchiveError::Read);
                content=std::move(*cached.content);
            }
            const auto modified=info.lastModified().toMSecsSinceEpoch();
            entries.push_back({name,content,modified});
            const auto parts = relative.split('/');
            bool unpackable = parts.size() <= 2 && !hidden;
            if(parts.size()==2) unpackable&=!QFileInfo(QDir(folder).filePath(parts.front())).isHidden();
            result.files.push_back({info.absoluteFilePath(),info.fileName(),std::move(content),modified,unpackable});
        }
        if(entries.size()>65535) return fail(PreparedArchiveError::TooLarge);
    }
    result.archive=prepare_archive_content(entries,limit,progress,PreparedArchiveMode::Folder);
    if(!result.archive.content) result.files.clear();
    return result;
}

} // namespace telegram_like::client::app_desktop
