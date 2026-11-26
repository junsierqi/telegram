#include "app_desktop/desktop_story_media.h"
#include <QSaveFile>
#include <algorithm>
#include <array>

namespace telegram_like::client::app_desktop {

bool native_valid_story_video(const NativeStoryVideo& video){
    return !video.cached||(video.cached->content.size()>0&&!video.cached->filename.isEmpty());
}

bool native_save_story_video(const NativeStoryVideoAsset& video,const QString& path,QString* error){
    if(error)error->clear();
    if(path.isEmpty()||video.content.size()<=0){if(error)*error="The cached video is unavailable.";return false;}
    auto input=video.content.open(error);if(!input)return false;
    QSaveFile output(path);output.setDirectWriteFallback(false);
    if(!output.open(QIODevice::WriteOnly)){if(error)*error=output.errorString();return false;}
    std::array<char,64*1024> buffer{};qint64 left=video.content.size();
    while(left>0){
        const auto count=input->read(buffer.data(),std::min<qint64>(left,buffer.size()));
        if(count<=0||output.write(buffer.data(),count)!=count){
            if(error)*error=count<=0?input->errorString():output.errorString();
            output.cancelWriting();return false;
        }
        left-=count;
    }
    if(!output.commit()){if(error)*error=output.errorString();return false;}
    return true;
}

} // namespace telegram_like::client::app_desktop
