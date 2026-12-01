#include <rlottie.h>
#include <QCoreApplication>
#include <QFile>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <iostream>
int main(int argc,char** argv) {
 QCoreApplication app(argc,argv); if(argc!=3) return 2;
 QFile file(QString::fromLocal8Bit(argv[1])); if(!file.open(QIODevice::ReadOnly)) return 3;
 const auto bytes=file.readAll(); auto animation=rlottie::Animation::loadFromData(std::string(bytes.constData(),bytes.size()),"native-sharing");
 if(!animation || animation->totalFrame()!=90 || animation->frameRate()!=60) return 4;
 QDir directory(QString::fromLocal8Bit(argv[2])); directory.mkpath(".");
 for(int scale=1;scale<=3;++scale) {
  const int side=120*scale; QImage atlas(side*30,side*3,QImage::Format_ARGB32_Premultiplied); atlas.fill(Qt::transparent);
  for(int frame=0;frame<90;++frame) { QImage image(side,side,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent); rlottie::Surface surface(reinterpret_cast<uint32_t*>(image.bits()),side,side,image.bytesPerLine()); animation->renderSync(frame,surface); QPainter painter(&atlas); painter.drawImage((frame%30)*side,(frame/30)*side,image); }
  if(!atlas.save(directory.filePath(QString("stop@%1x.png").arg(scale)))) return 5;
 }
 std::cout << "frames=90 fps=60 canvas=120 grid=30x3\n"; return 0;
}
