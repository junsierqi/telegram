// Exports the original generator's order and aliases; does not parse emoji.txt.
#include "codegen/emoji/data.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    if(app.arguments().size()!=3) {
        std::cerr<<"Usage: native_emoji_catalog <original emoji.txt> <output.json>\n";
        return 2;
    }
    const auto data=codegen::emoji::PrepareData(app.arguments()[1],{});
    if(data.list.empty() || data.categories.size()!=8 || data.map.empty()) return 3;
    QJsonArray items,aliases,categories;
    for(int index=0;index<int(data.list.size());++index) {
        const auto& item=data.list[index];
        items.push_back(QJsonObject{{"index",index},{"text",item.id+(item.postfixed?QString(QChar(codegen::emoji::kPostfix)):QString())},{"variated",item.variated},{"colored",item.colored}});
    }
    for(const auto& [id,index]:data.map) aliases.push_back(QJsonArray{id,index});
    for(const auto& category:data.categories) {
        QJsonArray indices;for(const auto index:category) indices.push_back(index);
        categories.push_back(indices);
    }
    QFile output(app.arguments()[2]);
    if(!output.open(QIODevice::WriteOnly)) return 4;
    const auto bytes=QJsonDocument(QJsonObject{{"items",items},{"aliases",aliases},{"categories",categories}}).toJson(QJsonDocument::Compact);
    if(output.write(bytes)!=bytes.size() || !output.flush()) return 5;
    std::cout<<items.size()<<" glyphs, "<<aliases.size()<<" aliases\n";
    return 0;
}
