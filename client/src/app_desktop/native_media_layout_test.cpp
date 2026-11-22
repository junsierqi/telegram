#include "native_media_layout.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    const auto fail=[](const char* message) { std::cerr<<message<<'\n'; return 1; };
    QFile file(argc>1?QString::fromLocal8Bit(argv[1]):QStringLiteral(NATIVE_MEDIA_LAYOUT_FIXTURE));
    if(!file.open(QIODevice::ReadOnly)) return fail("cannot read original-source layout fixtures");
    const auto root=QJsonDocument::fromJson(file.readAll()).object();
    if(root["reference_pin"].toString()!="bf4f714036f21c750d535dab199c811b3f9bfdd4" || !root["unmodified_original_cpp"].toBool()) return fail("fixture provenance changed");
    const auto cases=root["cases"].toArray(); if(cases.size()!=280) return fail("missing original-source cases");
    using telegram_like::client::app_desktop::native_media_group_layout;
    int index=0;
    for(const auto& value:cases) {
        const auto item=value.toObject(); std::vector<QSize> sizes;
        for(const auto& size:item["sizes"].toArray()) { const auto pair=size.toArray(); sizes.emplace_back(pair[0].toInt(),pair[1].toInt()); }
        const auto actual=native_media_group_layout(sizes,root["width"].toInt(),root["min_width"].toInt(),root["spacing"].toInt()); const auto expected=item["layout"].toArray();
        if(actual.size()!=expected.size()) return fail("layout item count mismatch");
        for(int i=0;i<expected.size();++i) { const auto rect=expected[i].toArray(); if(actual[i]!=QRect(rect[0].toInt(),rect[1].toInt(),rect[2].toInt(),rect[3].toInt())) { std::cerr<<"original geometry mismatch: case "<<index<<" tile "<<i<<'\n'; return 1; } }
        ++index;
    }
    if(!native_media_group_layout({},308,50,2).empty() || !native_media_group_layout({QSize(0,20)},308,50,2).empty() || !native_media_group_layout(std::vector<QSize>(11,QSize(20,20)),308,50,2).empty()) return fail("invalid layout request accepted");
    std::cout<<"280 unmodified-original layout geometries matched; invalid inputs rejected\n"; return 0;
}
