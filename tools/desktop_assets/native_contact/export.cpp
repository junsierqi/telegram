#include <rlottie.h>
#include <QCoreApplication>
#include <QFile>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <iostream>
int main(int argc,char**argv) {
 QCoreApplication app(argc,argv); if(argc!=4) return 2;
 QFile source(QString::fromLocal8Bit(argv[1])); if(!source.open(QIODevice::ReadOnly)) return 3;
 auto bytes=source.readAll(); auto animation=rlottie::Animation::loadFromData(std::string(bytes.constData(),bytes.size()),"native-contact"); if(!animation || animation->totalFrame()<22) return 4;
 QDir directory(QString::fromLocal8Bit(argv[2])); directory.mkpath(".");
 std::cout << "frames=" << animation->totalFrame() << " fps=" << animation->frameRate() << "\n";
 for(int scale=1;scale<=3;++scale) {
  const int side=44*scale; QImage atlas(side*22,side,QImage::Format_ARGB32_Premultiplied); atlas.fill(Qt::transparent);
  for(int frame=0;frame<22;++frame) { QImage image(side,side,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent); rlottie::Surface surface(reinterpret_cast<uint32_t*>(image.bits()),side,side,image.bytesPerLine()); animation->renderSync(frame,surface); QPainter painter(&atlas); painter.drawImage(frame*side,0,image); }
  if(!atlas.save(directory.filePath(QString::fromLocal8Bit(argv[3])+QString("@%1x.png").arg(scale)))) return 5;
 }
 return 0;
}
