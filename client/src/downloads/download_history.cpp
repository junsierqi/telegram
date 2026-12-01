#include "downloads/download_history.h"
#include "text/search_words.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <algorithm>
namespace telegram_like::client::downloads {
QString history_row_id(const LocalDownload& value) {
    const bool message=value.key.origin==LocalDownloadOrigin::Attachment&&!value.details.message_id.isEmpty();
    return QString::fromUtf8(QJsonDocument(QJsonArray{value.key.account,value.key.peer,
        value.key.origin==LocalDownloadOrigin::Attachment?"attachment":"generated-file",
        message?"message":"object",message?value.details.message_id:value.key.attachment}).toJson(QJsonDocument::Compact));
}
QVector<DownloadHistoryRow> history_rows(const LocalDownloadIndex& index,const QString& account,const QString& query) {
    QVector<DownloadHistoryRow> result;QMap<QString,qsizetype> groups;
    if(account.isEmpty())return result;
    for(const auto& file:index.records()){
        if(file.key.account!=account||file.size<=0)continue;
        const auto id=history_row_id(file);auto found=groups.constFind(id);
        if(found==groups.cend()){
            groups.insert(id,result.size());DownloadHistoryRow row;row.id=id;row.latest=file;row.copies.push_back(file);result.push_back(std::move(row));
        }else{
            auto& row=result[*found];row.copies.push_back(file);
            if(file.details.started_ms>=row.latest.details.started_ms)row.latest=file;
        }
    }
    for(auto& row:result){
        row.name=row.latest.details.display_name.isEmpty()?QFileInfo(row.latest.path).fileName():row.latest.details.display_name;
        for(const auto& copy:row.copies)if(copy.key==row.latest.key&&LocalDownloadIndex::valid(copy)
            &&(!row.usable||copy.details.started_ms>=row.usable->details.started_ms))row.usable=copy;
        row.available=row.usable.has_value();
        row.search_terms=text::search_words(row.name+' '+QFileInfo(row.latest.path).fileName());
    }
    const auto words=text::search_words(query);
    result.erase(std::remove_if(result.begin(),result.end(),[&](const auto& row){return !text::matches_word_prefixes(row.search_terms,words);}),result.end());
    std::stable_sort(result.begin(),result.end(),[](const auto& a,const auto& b){return a.latest.details.started_ms>b.latest.details.started_ms;});
    return result;
}
DownloadDeletePlan prepare_history_delete(LocalDownloadIndex& index,const QString& account,const QStringList& ids) {
    DownloadDeletePlan plan;
    if(account.isEmpty()||ids.isEmpty())return plan;
    const QSet<QString> chosen(ids.begin(),ids.end());
    for(const auto& value:index.records())if(value.key.account==account&&chosen.contains(history_row_id(value)))plan.files.push_back(value);
    if(!index.forget_entries(plan.files)){plan.files.clear();plan.error="Download history could not be updated. No files were deleted.";}
    return plan;
}
DownloadFileRemoval remove_recorded_file(const LocalDownload& value,const LocalDownloadIndex* index) {
    if(index&&index->contains_location(value.path))return DownloadFileRemoval::Changed;
    const QFileInfo file(value.path);
    // Never recurse or remove directories, including for a changed record.
    if(!file.exists()&&!file.isSymLink())return DownloadFileRemoval::AlreadyMissing;
    if(!LocalDownloadIndex::valid(value))return DownloadFileRemoval::Changed;
    return QFile::remove(value.path)?DownloadFileRemoval::Removed:DownloadFileRemoval::Failed;
}
}
