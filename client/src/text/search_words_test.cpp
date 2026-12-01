#include "text/search_words.h"
#include <QCoreApplication>
#include <cstdlib>
#include <iostream>
using namespace telegram_like::client::text;
void check(bool value){if(!value)std::abort();}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    check(search_words("  Report_2026 (final).TXT ")==QStringList({"report","2026","final","txt"}));
    check(search_words(QStringLiteral("r\u00e9sum\u00e9 caf\u00e9 na\u00efve \u0451 \uff21\uff22\uff23"))==QStringList({"resume","cafe","naive",QStringLiteral("\u0435"),"abc"}));
    check(search_words(QStringLiteral("e\u0301 \u0627\u0674 \u0646\ufc5e"))==QStringList({"e",QStringLiteral("\u0627"),QStringLiteral("\u0646")}));
    check(search_words("a/b #tag &name")==QStringList({"a/b","#tag","&name"}));
    const auto terms=search_words("report_final_2026.txt");
    check(matches_word_prefixes(terms,search_words("fi re 20"))&&!matches_word_prefixes(terms,search_words("port"))&&!matches_word_prefixes(terms,search_words("re absent"))&&matches_word_prefixes(terms,{}));
    QString supplementary; supplementary+=QChar::highSurrogate(0x1f600);supplementary+=QChar::lowSurrogate(0x1f600);
    check(search_words(supplementary)==QStringList{supplementary});
    check(search_words(QString("one")+QChar(u'\0')+"two")==QStringList({"one","two"}));
    check(search_words(" \t\n @-+()[]{}<>,.:!_;\"' ").isEmpty());
    std::cout<<"[ok] shared QtCore source search lowercase/accent-diacritic/fullwidth/Cyrillic/supplementary/literal splitter/all-word prefix semantics\n";
}
