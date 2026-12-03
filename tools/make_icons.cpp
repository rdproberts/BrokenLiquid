// Renders SVG files to Windows icons (.ico) with every size Explorer asks for. The results are kept
// in resources/app. Build and run by hand after changing an SVG there:
//   cmake --build --preset dev --target make_icons
//   make_icons <file.svg> <file.ico> [<png> <size>]
// A file named <file>-small.svg beside it is used for 32 pixels and less.

#include <QBuffer>
#include <QDataStream>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QSvgRenderer>

#include <cstdio>

static QImage render(const QString& svg, int size) {
    QString source = svg;
    const QString small = QString(svg).replace(QLatin1String(".svg"), QLatin1String("-small.svg"));
    if (size <= 32 && QFile::exists(small)) {
        source = small;
    }
    QSvgRenderer renderer(source);
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    renderer.render(&painter);
    return image;
}

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    const QStringList args = QCoreApplication::arguments();
    if (args.size() != 3 && args.size() != 5) {
        std::fprintf(stderr, "make_icons <file.svg> <file.ico> [<png> <size>]\n");
        return 2;
    }
    if (!QSvgRenderer(args[1]).isValid()) {
        std::fprintf(stderr, "%s is not a picture\n", qPrintable(args[1]));
        return 1;
    }
    const QList<int> sizes{16, 20, 24, 32, 40, 48, 64, 96, 128, 256};
    QList<QByteArray> images;
    for (const int size : sizes) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        render(args[1], size).save(&buffer, "PNG");
        images << png;
    }
    QFile file(args[2]);
    if (!file.open(QIODevice::WriteOnly)) {
        std::fprintf(stderr, "%s cannot be written\n", qPrintable(args[2]));
        return 1;
    }
    QDataStream out(&file);
    out.setByteOrder(QDataStream::LittleEndian);
    out << quint16(0) << quint16(1) << quint16(sizes.size());
    quint32 offset = 6 + 16 * static_cast<quint32>(sizes.size());
    for (qsizetype i = 0; i < sizes.size(); ++i) {
        const quint8 side = sizes[i] == 256 ? 0 : static_cast<quint8>(sizes[i]);
        out << side << side << quint8(0) << quint8(0) << quint16(1) << quint16(32) << quint32(images[i].size()) << offset;
        offset += static_cast<quint32>(images[i].size());
    }
    for (const QByteArray& png : images) {
        out.writeRawData(png.constData(), static_cast<int>(png.size()));
    }
    if (args.size() == 5) {
        return render(args[1], args[4].toInt()).save(args[3]) ? 0 : 1;
    }
    return 0;
}
