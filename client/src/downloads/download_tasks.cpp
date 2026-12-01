#include "downloads/download_tasks.h"
#include <algorithm>
#include <limits>
#include <utility>
namespace telegram_like::client::downloads {
QString DownloadTasks::begin(QString owner,QString peer,QString attachment,QString name,qint64 started){
    if(owner.isEmpty()||attachment.isEmpty()||name.isEmpty()||started<0||next_==std::numeric_limits<quint64>::max())return {};
    const auto id=QString::number(++next_);tasks_.insert(id,{id,std::move(owner),std::move(peer),std::move(attachment),std::move(name),started,false});return id;
}
std::optional<DownloadTask> DownloadTasks::task(const QString& id,const QString& owner)const{
    const auto i=tasks_.constFind(id);if(i==tasks_.cend()||i->owner!=owner)return {};return *i;
}
QVector<DownloadTask> DownloadTasks::active(const QString& owner)const{
    QVector<DownloadTask> result;for(const auto& task:tasks_)if(task.owner==owner&&!task.cancelled)result.push_back(task);
    std::sort(result.begin(),result.end(),[](const auto& a,const auto& b){return a.started_ms!=b.started_ms?a.started_ms>b.started_ms:a.id.toULongLong()>b.id.toULongLong();});return result;
}
bool DownloadTasks::mayCommit(const QString& id,const QString& owner)const{const auto value=task(id,owner);return value&&!value->cancelled;}
bool DownloadTasks::cancel(const QString& id,const QString& owner){if(!mayCommit(id,owner))return false;tasks_[id].cancelled=true;return true;}
bool DownloadTasks::finish(const QString& id,const QString& owner){if(!task(id,owner))return false;tasks_.remove(id);return true;}
}
