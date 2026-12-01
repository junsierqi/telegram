#pragma once
#include <QString>
#include <QStringList>
namespace telegram_like::client::text {
QStringList search_words(QString);
bool matches_word_prefixes(const QStringList& terms,const QStringList& query);
}
