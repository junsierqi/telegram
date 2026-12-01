#include "emoji/keyword_index.h"

#include <QCoreApplication>
#include <iostream>
#include <stdexcept>

using namespace telegram_like::client::emoji;
namespace {
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    try{
        KeywordIndex index;QString error;
        const auto resolve=[](const QString& text){return text=="unsupported"?QString():text;};
        KeywordPackUpdate english{"en",0,1,{{" Smile ",{"A","B"},false},{"smiling",{"B","C"},false},{"other",{"unsupported"},false},{"hi",{"H"},false},{"ab",{"X"},false},{"10",{"N"},false},{"copyright",{QString(QChar(0xa9))},false}}};
        require(index.apply(english,resolve,&error)&&error.isEmpty(),"Initial pack failed");
        const auto prefix=index.query("SMI");require(prefix.size()==3&&prefix[0]==KeywordMatch{"A","smile","A"}&&prefix[2].token=="C","Normalized prefix order or dedup changed");
        require(index.query(" smile").isEmpty()&&index.query("mil").isEmpty(),"Query was trimmed or became substring matching");
        require(index.query("smile",true).size()==2&&index.query("smi",true).isEmpty()&&index.query("ab",true).isEmpty()&&index.query("hi",true).size()==1&&index.query("10",true).isEmpty(),"Source exact-key exclusions failed");
        const auto copyright=index.query("copy");require(copyright.size()==1&&copyright.front().token==QString(QChar(0xa9))+QChar(0xfe0f)&&copyright.front().replacement==QString(QChar(0xa9)),"Canonical postfix lost original replacement");
        KeywordPackUpdate german{"de",0,4,{{QString::fromUtf8("LÄCHELN"),{"B","D"},false},{"smile",{"D","A"},false}}};require(index.apply(german,resolve),"Second language failed");
        require(index.query(QString::fromUtf8("LÄC")).size()==2&&index.query("smil").size()==4&&index.query("smile").front().token=="D","Unicode case, language order or cross-language dedup failed");
        const auto before=index.query("smile");auto invalid=english;invalid.from_version=0;invalid.version=2;require(!index.apply(invalid,resolve,&error)&&index.version("en")==1&&index.query("smile")==before,"Version conflict changed index");
        invalid.from_version=1;invalid.changes={{"smile",{"Z"},false},{"bad",{QString()},false}};require(!index.apply(invalid,resolve,&error)&&index.query("smile")==before,"Partial invalid update leaked changes");
        KeywordPackUpdate delta{"en",1,2,{{"smile",{"A","B"},true},{"smiling",{"B"},true},{"sun",{"S"},false}}};require(index.apply(delta,resolve)&&index.version("en")==2,"Delta failed");
        require(index.query("smile",true).size()==2&&index.query("smiling").size()==1&&index.query("smiling").front().token=="C"&&index.query("sun").size()==1,"Deletion removed wrong keyword/replacement/language");
        require(index.maxQueryLength()==9,"Maximum query length changed");
        index.clear();require(index.query("smile").isEmpty()&&index.version("en")==0&&index.maxQueryLength()==0,"Clear retained packs");
        KeywordIndex aliases;const auto heart=QString(QChar(0x2764)),heartWithPostfix=heart+QChar(0xfe0f);
        const auto canonical=[](QString text){text.remove(QChar(0xfe0f));return text;};
        require(aliases.apply({"en",0,1,{{"heart",{heart,heartWithPostfix},false}}},canonical)&&aliases.query("heart").size()==1,"Canonical glyph aliases duplicated search results");
        require(aliases.apply({"en",1,2,{{"heart",{heart},true}}},canonical)&&aliases.query("heart").size()==1&&aliases.query("heart").front().replacement==heartWithPostfix,"Deleting one replacement removed a different alias");
        std::cout<<"[ok] common QtCore emoji keyword versions/atomic delta/languages/Unicode lower/prefix-exact exclusions/dedup/canonical replacement/clear\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<"[FAIL] "<<error.what()<<'\n';return 1;}
}
