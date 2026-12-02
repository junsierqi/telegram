#include "presentation/message_media_summary.h"
#include "chat/chat_store.h"
#include <QCoreApplication>
#include <QTranslator>
#include <array>
#include <cstdlib>
#include <iostream>
using namespace telegram_like::client;
void check(bool ok){if(!ok)std::abort();}
class SummaryTranslation final:public QTranslator {
public:
    bool isEmpty()const override{return false;}
    QString translate(const char* context,const char* source,const char*,int)const override{
        if(QByteArray(context)!="MessageMediaSummary")return {};
        if(QByteArray(source)=="Sticker")return "Pegatina";
        if(QByteArray(source)=="%1 Sticker")return "Pegatina (%1)";
        if(QByteArray(source)=="%1, %2")return "%2 :: %1";
        if(QByteArray(source)=="Deleted message")return "Eliminado";
        return {};
    }
};
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);chat::Message m;m.attachment_id="opaque:attachment";m.filename="not-a-label.bin";
    const auto emoji=QString::fromUcs4(U"\U0001F914");
    const std::array formats={media::StickerFormat::Webp,media::StickerFormat::Tgs,media::StickerFormat::Webm};
    for(const auto format:formats){
        m.mime_type=media::sticker_mime(format);m.document_media=media::DocumentMedia{media::DocumentMediaKind::Sticker,64,64,0,media::StickerDocument{format,media::StickerSetKind::Regular,emoji.toStdString(),"set"}};
        m.text="Caption must not replace a sticker";check(presentation::message_media_summary(m)==emoji+" Sticker");check(presentation::message_media_summary(m,true)==emoji+" Sticker");
        m.document_media->sticker->alt.clear();check(presentation::message_media_summary(m)=="Sticker");
        m.document_media->sticker->alt="<b>literal</b>";auto owned=presentation::message_media_summary(m);m.document_media->sticker->alt.clear();check(owned=="<b>literal</b> Sticker");
        m.document_media.reset();check(!presentation::message_media_summary(m)); // No MIME-only promotion.
    }
    m.mime_type="video/mp4";m.document_media=media::DocumentMedia{media::DocumentMediaKind::Animation,64,48,1000};m.text="caption";
    check(presentation::message_media_summary(m)=="GIF, caption"&&presentation::message_media_summary(m,true)=="GIF");m.text.clear();check(presentation::message_media_summary(m)=="GIF");
    m.document_media.reset();m.mime_type="image/gif";m.text="[system] literal\ncaption";check(presentation::message_media_summary(m)=="GIF, [system] literal\ncaption");
    m.mime_type="image/webp";check(!presentation::message_media_summary(m));m.mime_type="audio/ogg";check(!presentation::message_media_summary(m));
    m.mime_type="video/mp4";m.document_media=media::DocumentMedia{media::DocumentMediaKind::Sticker,64,64,0,media::StickerDocument{}};check(!presentation::message_media_summary(m));
    m.attachment_id.clear();m.mime_type="image/gif";check(!presentation::message_media_summary(m));m.deleted=true;check(presentation::message_media_summary(m)=="Deleted message");
    SummaryTranslation translator;check(QCoreApplication::installTranslator(&translator));check(presentation::message_media_summary(m)=="Eliminado");m.deleted=false;m.attachment_id="opaque";m.mime_type="image/webp";m.document_media->sticker->alt=emoji.toStdString();
    check(presentation::message_media_summary(m)=="Pegatina ("+emoji+")");m.document_media->sticker->alt.clear();check(presentation::message_media_summary(m)=="Pegatina");
    m.document_media.reset();m.mime_type="image/gif";m.text="caption";check(presentation::message_media_summary(m)=="caption :: GIF");QCoreApplication::removeTranslator(&translator);
    m.text.clear();
    m.mime_type = "audio/wav";
    m.filename = "recording.wav";
    m.document_media = media::DocumentMedia{media::DocumentMediaKind::Voice};
    check(presentation::message_media_summary(m) == "Voice message");
    m.filename = "voice-message.wav";
    m.document_media = media::DocumentMedia{media::DocumentMediaKind::Music};
    check(presentation::message_media_summary(m) == "voice-message.wav");
    m.mime_type = "video/mp4";
    m.filename = "clip.mp4";
    m.document_media = media::DocumentMedia{media::DocumentMediaKind::VideoNote};
    check(presentation::message_media_summary(m) == "Video message");
    std::cout<<"[ok] shared QtCore known document summaries/voice-music-video-note/source sticker-alt/GIF-caption-hide/no MIME promotion/literal/deleted/owned values/dynamic translation\n";
}
