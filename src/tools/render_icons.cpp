// od-render-icons: draws the application icon (the mascot, spec 15.1) into packaging/icons.
//   od-render-icons <out-dir>
// Writes orchestra-desk-<N>.png for the hicolor theme, orchestra-desk.ico (Windows) and orchestra-desk.icns
// (macOS). PNG payloads inside ICO and ICNS keep the tool free of image-format plugins.
#include <cstdio>
#include <utility>
#include <vector>

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QtEndian>

#include "od/ui/mascot/Mascot.hpp"
#include "od/ui/theme/Theme.hpp"

namespace {

QByteArray png(int size) {
  od::ui::MascotWidget mascot(size);
  mascot.setTokens(od::ui::tokensFor(false));
  mascot.animator().setReducedMotion(true);
  mascot.resize(size, size);
  QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  mascot.render(&image, {}, {}, QWidget::DrawChildren);
  QByteArray bytes;
  QBuffer buffer(&bytes);
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "PNG");
  return bytes;
}

void append16(QByteArray& b, quint16 v) {
  v = qToLittleEndian(v);
  b.append(reinterpret_cast<const char*>(&v), 2);
}
void append32(QByteArray& b, quint32 v, bool big = false) {
  v = big ? qToBigEndian(v) : qToLittleEndian(v);
  b.append(reinterpret_cast<const char*>(&v), 4);
}

QByteArray ico(const std::vector<std::pair<int, QByteArray>>& images) {
  QByteArray out;
  append16(out, 0);
  append16(out, 1);
  append16(out, static_cast<quint16>(images.size()));
  auto offset = static_cast<quint32>(6 + 16 * images.size());
  for (const auto& [size, data] : images) {
    out.append(static_cast<char>(size >= 256 ? 0 : size));
    out.append(static_cast<char>(size >= 256 ? 0 : size));
    out.append('\0');
    out.append('\0');
    append16(out, 1);
    append16(out, 32);
    append32(out, static_cast<quint32>(data.size()));
    append32(out, offset);
    offset += static_cast<quint32>(data.size());
  }
  for (const auto& entry : images) {
    out.append(entry.second);
  }
  return out;
}

QByteArray icns(const std::vector<std::pair<const char*, QByteArray>>& entries) {
  QByteArray body;
  for (const auto& [type, data] : entries) {
    body.append(type, 4);
    append32(body, static_cast<quint32>(data.size() + 8), true);
    body.append(data);
  }
  QByteArray out("icns");
  append32(out, static_cast<quint32>(body.size() + 8), true);
  return out + body;
}

bool write(const QString& path, const QByteArray& data) {
  QFile f(path);
  return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}

}  // namespace

int main(int argc, char* argv[]) {
  QApplication app(argc, argv);
  if (argc != 2) {
    std::fputs("usage: od-render-icons <out-dir>\n", stderr);
    return 2;
  }
  const QDir dir(QString::fromLocal8Bit(argv[1]));
  bool ok = true;
  for (int size : {16, 24, 32, 48, 64, 128, 256, 512}) {
    ok = ok && write(dir.filePath(QStringLiteral("orchestra-desk-%1.png").arg(size)), png(size));
  }
  ok = ok && write(dir.filePath(QStringLiteral("orchestra-desk.ico")),
                   ico({{16, png(16)}, {24, png(24)}, {32, png(32)}, {48, png(48)}, {64, png(64)}, {256, png(256)}}));
  ok = ok && write(dir.filePath(QStringLiteral("orchestra-desk.icns")), icns({{"icp4", png(16)},
                                                                              {"icp5", png(32)},
                                                                              {"icp6", png(64)},
                                                                              {"ic07", png(128)},
                                                                              {"ic08", png(256)},
                                                                              {"ic09", png(512)},
                                                                              {"ic10", png(1024)}}));
  if (!ok) {
    std::fputs("od-render-icons: could not write the icons\n", stderr);
    return 1;
  }
  return 0;
}
