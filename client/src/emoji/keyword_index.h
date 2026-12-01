#pragma once

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>

namespace telegram_like::client::emoji {

struct KeywordChange {
    QString keyword;
    QStringList replacements;
    bool removed=false;
};
struct KeywordPackUpdate {
    QString language;
    int from_version=0,version=0;
    QVector<KeywordChange> changes;
};
struct KeywordMatch {
    QString token,label,replacement;
    bool operator==(const KeywordMatch&)const=default;
};

// Shared Qt frontend text logic, independent of Widgets, QML and sprite assets.
// The adapter resolves supported canonical glyphs; an empty result skips a glyph.
// Pack updates are applied to a copy and published only after validation.
class KeywordIndex {
public:
    using Resolver=std::function<QString(const QString&)>;
    [[nodiscard]] bool apply(const KeywordPackUpdate&,const Resolver&,QString* error=nullptr);
    [[nodiscard]] QVector<KeywordMatch> query(const QString&,bool exact=false)const;
    [[nodiscard]] int version(const QString& language)const;
    [[nodiscard]] int maxQueryLength()const;
    void clear(){packs_.clear();}
private:
    struct Entry {QString token,replacement;bool operator==(const Entry&)const=default;};
    struct Pack {int version=0;QMap<QString,QVector<Entry>> keywords;};
    QMap<QString,Pack> packs_;
};

} // namespace telegram_like::client::emoji
