#include <rlottie.h>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <iostream>

int main(int argc, char **argv) {
 QCoreApplication app(argc, argv);
 if (argc != 4) return 2;
 QFile input(QString::fromLocal8Bit(argv[1]));
 if (!input.open(QIODevice::ReadOnly)) return 3;
 const auto bytes = input.readAll();
 auto animation = rlottie::Animation::loadFromData(
  std::string(bytes.constData(), bytes.size()), "native-photo-tool");
 if (!animation || animation->totalFrame() != 30) return 4;
 QDir directory(QString::fromLocal8Bit(argv[2]));
 if (!directory.mkpath(".")) return 5;
 std::cout << "frames=" << animation->totalFrame() << " fps=" << animation->frameRate() << "\n";
 for (int scale = 1; scale <= 3; ++scale) {
  const int side = 20 * scale;
  QImage atlas(side * 30, side, QImage::Format_ARGB32_Premultiplied);
  atlas.fill(Qt::transparent);
  for (int frame = 0; frame < 30; ++frame) {
   QImage image(side, side, QImage::Format_ARGB32_Premultiplied);
   image.fill(Qt::transparent);
   rlottie::Surface surface(reinterpret_cast<uint32_t*>(image.bits()), side, side, image.bytesPerLine());
   animation->renderSync(frame, surface);
   QPainter painter(&atlas);
   painter.drawImage(frame * side, 0, image);
  }
  if (!atlas.save(directory.filePath(QString::fromLocal8Bit(argv[3]) + QString("@%1x.png").arg(scale)))) return 6;
 }
 return 0;
}
