#include "app_desktop/desktop_rich_text.h"
#include <QGuiApplication>
#include <QStringList>
#include <iostream>
#include <stdexcept>

using namespace telegram_like::client::app_desktop;
int main(int argc,char** argv) {
    std::cerr<<"[unit] starting Qt Gui\n";
    QGuiApplication app(argc,argv);
    std::cerr<<"[unit] Qt Gui ready\n";
    try {
        const auto require=[](bool value,const char* reason) {if(!value) throw std::runtime_error(reason);};
        const auto check=[&](const QString& html,const QString& plain,const QString& text,int offset,int length,const QString& tag) {
            std::cerr<<"[unit] check "<<html.toStdString()<<std::endl;
            auto result=native_parse_clipboard_html(html,plain);require(bool(result),"HTML unexpectedly fell back to plain");
            if(result->text!=text) {std::cerr<<"expected text="<<text.toStdString()<<" actual="<<result->text.toStdString()<<'\n';throw std::runtime_error("HTML text differs");}
            require(result->spans.size()==1,"HTML tag count differs");const auto& span=result->spans[0];
            require(span.offset==offset && span.length==length && span.tags==tag,"HTML tag range/id differs");
        };
        const auto plain=[&](const QString& html,const QString& original) {std::cerr<<"[unit] plain "<<html.toStdString()<<std::endl;require(!native_parse_clipboard_html(html,original),"HTML did not request native plain fallback");};
        plain("<b>whole</b>","whole");plain("<b>A</b><b>B</b>","AB");
        check("<b>bold</b> plain","bold plain","bold plain",0,4,"**");
        check("<b>one<i>two</i>three</b>","onetwothree","onetwothree",3,3,"__");
        check("<b>x<span style='font-weight:normal'>y</span></b> z","xy z","xy z",0,2,"**");
        check("a <span style='font-weight:600'>b</span> c","a b c","a b c",2,1,"**");
        plain("a <span style='font-weight:599'>b</span> c","a b c");
        check("<style>.x {font-weight:600;font-style:italic}</style>a <span class=x>b</span> c","a b c","a b c",2,1,"**\\__");
        check("a <i hidden>never</i><b>b</b><script>ignored</script> c","a b c","a b c",2,1,"**");
        check("a <b>A&nbsp;&#x1F600;&amp;</b> z",QString::fromUtf8("a A 😀& z"),QString::fromUtf8("a A 😀& z"),2,5,"**");
        check("<blockquote>one<br>two</blockquote>","one\ntwo","one\ntwo",0,7,">");
        check("<pre>one\n two</pre> tail","one\n two\ntail","one\n two\ntail",0,8,QString(3,QChar(96)));
        check("a <span class=tg-spoiler>secret</span> z","a secret z","a secret z",2,6,"||");
        check("a <a href='https://telegram.org'>site</a> z","a site z","a site z",2,4,"https://telegram.org");
        plain("a <a href='https://telegram.org'>https://telegram.org</a> z","a https://telegram.org z");
        plain("a <a href='javascript:alert(1)'>site</a> z","a site z");
        plain("a <a href='ftp://example.com'>site</a> z","a site z");
        plain("<b>@alice</b> hi","@blake hi");
        check("<b>@alice</b> hi","@alice hi","@alice hi",0,6,"**");
        // Native guards only a leading mention,not arbitrary plain/HTML text.
        check("a <b>b</b>","different plain text","a b",2,1,"**");
        check("<div>a <b>b</b></div><div>c</div>","a b\nc","a b\nc",2,1,"**");
        check("a <b>one\r\n  two</b> z","a one two z","a one two z",2,7,"**");
        plain("<b>unfinished","unfinished");
        NativeRichTextState draft;draft.text="**typed** plain";const auto before=draft;const auto applied=native_apply_typed_markdown(draft);
        require(draft==before && applied.text=="typed plain" && applied.spans.size()==1 && applied.spans[0].tags=="**","extracted Markdown changed semantics");
        draft.text="http://test.com/__test__/test";require(native_apply_typed_markdown(draft)==draft,"extracted URL guard changed");
        std::cout<<"native rich text source semantic fixtures passed\n";
        return 0;
    } catch(const std::exception& error) {std::cerr<<"native rich text fixture failed: "<<error.what()<<'\n';return 1;}
}
