#include <rlottie.h>
#include <QCoreApplication>
#include <QFile>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <iostream>
int main(int argc,char** argv){QCoreApplication app(argc,argv);if(argc!=4)return 2;QFile file(QString::fromLocal8Bit(argv[1]));if(!file.open(QIODevice::ReadOnly))return 3;const auto raw=file.readAll();auto animation=rlottie::Animation::loadFromData(std::string(raw.constData(),raw.size()),argv[3]);if(!animation||animation->totalFrame()!=120||animation->frameRate()!=60)return 4;QDir folder(QString::fromLocal8Bit(argv[2]));folder.mkpath(".");for(int scale=1;scale<=8;++scale){const int side=20*scale;QImage atlas(side*10,side*6,QImage::Format_ARGB32_Premultiplied);atlas.fill(Qt::transparent);for(int frame=0;frame<60;++frame){QImage image(side,side,QImage::Format_ARGB32_Premultiplied);image.fill(Qt::transparent);rlottie::Surface surface(reinterpret_cast<uint32_t*>(image.bits()),side,side,image.bytesPerLine());animation->renderSync(frame*2,surface);QPainter painter(&atlas);painter.drawImage((frame%10)*side,(frame/10)*side,image);}if(!atlas.save(folder.filePath(QString::fromLocal8Bit(argv[3])+QString("@%1x.png").arg(scale))))return 5;}std::cout<<"source=120frames/60fps;limitFps=60frames/30fps step2;canvas20;DPR1..8\n";return 0;}
