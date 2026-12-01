#include "emoji/keyword_index.h"

#include <QSet>
#include <algorithm>

namespace telegram_like::client::emoji {
namespace {
bool skipExact(const QString& language,const QString& word){
    if(word.size()==1&&!word.front().isLetter())return true;
    if(word==QStringLiteral("10"))return true;
    if(language!=QStringLiteral("en"))return false;
    if(word.size()==1&&word.front()!=QChar('$')&&word.front().unicode()!=8364)return true;
    return word.size()==2&&word!=QStringLiteral("us")&&word!=QStringLiteral("uk")
        &&word!=QStringLiteral("hi")&&word!=QStringLiteral("ok");
}
QString canonicalInput(QString text){
    if(text.size()==1){const auto code=text.front().unicode();if(code==0x2122||code==0xa9||code==0xae)text+=QChar(0xfe0f);}
    return text;
}
}

bool KeywordIndex::apply(const KeywordPackUpdate& update,const Resolver& resolve,QString* error){
    const auto reject=[&](const char* text){if(error)*error=QString::fromLatin1(text);return false;};
    if(update.language.isEmpty()||update.language.size()>64||update.language!=update.language.trimmed()
        ||update.language!=update.language.toLower()||update.from_version<0||update.version<=0
        ||update.version<update.from_version||!resolve)return reject("invalid_keyword_pack");
    const auto previous=packs_.constFind(update.language);
    const int current=previous==packs_.cend()?0:previous->version;
    if(update.from_version!=current)return reject("keyword_version_conflict");
    if(update.version==current&&!update.changes.isEmpty())return reject("keyword_version_conflict");
    // Resource bounds are client limits, not an authoritative wire protocol.
    if(update.changes.size()>100000)return reject("keyword_pack_too_large");
    qsizetype replacements=0,characters=0;
    for(const auto& change:update.changes){replacements+=change.replacements.size();characters+=change.keyword.size();for(const auto& value:change.replacements)characters+=value.size();if(replacements>200000||characters>16*1024*1024)return reject("keyword_pack_too_large");}
    auto copy=previous==packs_.cend()?Pack{}:*previous;
    for(const auto& change:update.changes){
        const auto key=change.keyword.toLower().trimmed();
        if(key.size()>256||change.replacements.size()>4096)return reject("invalid_keyword_change");
        if(key.isEmpty())continue; // Source ignores empty normalized words.
        for(const auto& text:change.replacements)if(text.isEmpty()||text.size()>256)return reject("invalid_keyword_replacement");
        if(change.removed){
            auto found=copy.keywords.find(key);if(found==copy.keywords.end())continue;
            auto& entries=found.value();entries.erase(std::remove_if(entries.begin(),entries.end(),[&](const auto& value){return change.replacements.contains(value.replacement);}),entries.end());
            if(entries.isEmpty())copy.keywords.erase(found);
        }else{
            auto& entries=copy.keywords[key];
            for(const auto& replacement:change.replacements){
                const auto token=resolve(canonicalInput(replacement));if(token.isEmpty())continue;
                const Entry entry{token,replacement};if(!entries.contains(entry))entries.push_back(entry);
            }
            if(entries.isEmpty())copy.keywords.remove(key);
        }
    }
    copy.version=update.version;packs_[update.language]=std::move(copy);if(error)error->clear();return true;
}

QVector<KeywordMatch> KeywordIndex::query(const QString& text,bool exact)const{
    const auto normalized=text.toLower();QVector<KeywordMatch> result;if(normalized.isEmpty())return result;
    QSet<QString> seen;
    for(auto pack=packs_.cbegin();pack!=packs_.cend();++pack){
        if(exact&&skipExact(pack.key(),normalized))continue;
        for(auto word=pack->keywords.lowerBound(normalized);word!=pack->keywords.cend();++word){
            if(exact?word.key()!=normalized:!word.key().startsWith(normalized))break;
            for(const auto& entry:word.value())if(!seen.contains(entry.token)){seen.insert(entry.token);result.push_back({entry.token,word.key(),entry.replacement});}
        }
    }
    return result;
}
int KeywordIndex::version(const QString& language)const{const auto found=packs_.constFind(language);return found==packs_.cend()?0:found->version;}
int KeywordIndex::maxQueryLength()const{int result=0;for(const auto& pack:packs_)for(auto word=pack.keywords.cbegin();word!=pack.keywords.cend();++word)result=std::max(result,int(word.key().size()));return result;}

} // namespace telegram_like::client::emoji
