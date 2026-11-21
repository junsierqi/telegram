#include <rlottie.h>
#include <QCoreApplication>
#include <QFile>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QJsonDocument>
#include <QJsonObject>
#include <iostream>

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    if(argc!=3) return 2;
    QFile file(QString::fromLocal8Bit(argv[1]));
    if(!file.open(QIODevice::ReadOnly)) return 3;
    const auto bytes=file.readAll();
    auto animation=rlottie::Animation::loadFromData(std::string(bytes.constData(),bytes.size()),"native-wallet");
    if(!animation || !animation->totalFrame() || animation->totalFrame()>300) return 4;
    const int count=int(animation->totalFrame());
    QDir output(QString::fromLocal8Bit(argv[2])); output.mkpath(".");
    for(int scale=1;scale<=3;++scale) {
        const int side=52*scale;
        QImage atlas(side*count,side,QImage::Format_ARGB32_Premultiplied); atlas.fill(Qt::transparent);
        for(int frame=0;frame<count;++frame) {
            QImage image(side,side,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent);
            rlottie::Surface surface(reinterpret_cast<uint32_t*>(image.bits()),side,side,image.bytesPerLine());
            animation->renderSync(frame,surface);
            QPainter painter(&atlas); painter.drawImage(frame*side,0,image);
        }
        if(!atlas.save(output.filePath(QString("gram@%1x.png").arg(scale)))) return 5;
    }
    QFile metadata(output.filePath("frames.json"));
    if(!metadata.open(QIODevice::WriteOnly)) return 6;
    metadata.write(QJsonDocument(QJsonObject{{"frames",count},{"fps",animation->frameRate()},{"side",52}}).toJson());
    std::cout << "frames=" << count << " fps=" << animation->frameRate() << " side=52\n";
}
