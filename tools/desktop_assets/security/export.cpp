#include <rlottie.h>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <iostream>
int main(int argc,char** argv) {
 QCoreApplication app(argc,argv); if(argc!=4) return 2;
 QFile input(QString::fromLocal8Bit(argv[1])); if(!input.open(QIODevice::ReadOnly)) return 3;
 const auto data=input.readAll(); auto animation=rlottie::Animation::loadFromData(std::string(data.constData(),data.size()),"security-step"); if(!animation) return 4;
 const int count=int(animation->totalFrame()),columns=20,rows=(count+columns-1)/columns; if(count<1 || count>240) return 5;
 QDir folder(QString::fromLocal8Bit(argv[2])); folder.mkpath(".");
 for(int scale=1;scale<=3;++scale) {
  const int side=100*scale; QImage atlas(side*columns,side*rows,QImage::Format_ARGB32_Premultiplied); atlas.fill(Qt::transparent);
  for(int frame=0;frame<count;++frame) { QImage image(side,side,QImage::Format_ARGB32_Premultiplied); image.fill(Qt::transparent); rlottie::Surface surface(reinterpret_cast<uint32_t*>(image.bits()),side,side,image.bytesPerLine()); animation->renderSync(frame,surface); QPainter painter(&atlas); painter.drawImage((frame%columns)*side,(frame/columns)*side,image); }
  if(!atlas.save(folder.filePath(QString::fromLocal8Bit(argv[3])+QString("@%1x.png").arg(scale)))) return 6;
 }
 std::cout << "frames=" << count << " fps=" << animation->frameRate() << " canvas=100x100 grid=20x" << rows << "\n";
}
