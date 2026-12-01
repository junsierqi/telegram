#include "presentation/message_media_summary.h"
#include "chat/chat_store.h"
#include "media/document_media.h"
#include <QCoreApplication>

namespace telegram_like::client::presentation {
std::optional<QString> message_media_summary(const chat::Message& message,bool hide_caption){
    const auto translate=[](const char* text){return QCoreApplication::translate("MessageMediaSummary",text);};
    if(message.deleted)return translate("Deleted message");
    if(message.attachment_id.empty())return {};
    if(media::is_sticker(message.document_media,message.mime_type)){
        const auto alt=QString::fromStdString(message.document_media->sticker->alt);
        return alt.isEmpty()?translate("Sticker"):translate("%1 Sticker").arg(alt);
    }
    if(media::is_animation(message.document_media,message.mime_type)){
        const auto type=QStringLiteral("GIF");
        return hide_caption||message.text.empty()?type:translate("%1, %2").arg(type,QString::fromStdString(message.text));
    }
    return {};
}
} // namespace telegram_like::client::presentation
