// SPDX-License-Identifier: GPL-3.0-only
// Build with C++17, Qt Core/Gui, shared/protocol/{aurora_session_wire,aurora_bitrate}.c
// and shared/protocol on the include path.
#include "../../desktop/runtime/stream/qt-session/AuroraPrivacyLibrary.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QProcess>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <limits>
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    namespace lib = AuroraPrivacyLibrary;
    const auto realDir = lib::detail::directory();
    QStandardPaths::setTestModeEnabled(true);
    const auto dir = lib::detail::directory();
    CHECK(!dir.isEmpty() && dir != realDir);
    const QString first = "host/a", second = "host:a";
    const QVariantMap preset{{"kind", "preset"}, {"id", "aurora-black"}};
    if (argc == 3) {
        app.setApplicationName("OtherExecutable");
        CHECK(lib::saved(second) == preset);
        const auto style = lib::saved(first);
        CHECK(style.value("scale").toDouble() == 2 && style.value("x").toDouble() == .5);
        CHECK(lib::render(style) == app.arguments().at(2));
        return 0;
    }
    CHECK(!QFileInfo::exists(dir));
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const auto fallback = lib::saved(first);
    CHECK(fallback.size() == 2 && fallback.value("id") == "aurora-gradient");
    CHECK(!lib::commit("", preset) && !lib::commit(first, {{"kind", "preset"}, {"id", "unknown"}}));
    CHECK(lib::render(preset).isEmpty());
    CHECK(lib::renderedPath(QString(64, 'A')).isEmpty() && lib::renderedPath("../bad").isEmpty());
    CHECK(lib::importImage("relative.png").isEmpty());
    const auto source = tmp.filePath("sample.png");
    CHECK(lib::detail::store(source, "bogus") && lib::importImage(source).isEmpty());
    QImage image(1600, 900, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.fillRect(0, 450, 800, 450, Qt::red);
    }
    image.setText("private", "local only");
    CHECK(image.save(source));
    const auto item = lib::importImage(source);
    const auto id = item.value("id").toString();
    CHECK(item.size() == 8 && item.value("aspect").toDouble() == 1600.0 / 900);
    CHECK(id == lib::detail::sha(lib::detail::load(source, 8000000)));
    CHECK(lib::importImage(source) == item && lib::items().size() == 1);
    const auto preview = QUrl(item.value("previewUrl").toString()).toLocalFile();
    CHECK(preview != source && QImage(preview).size() == image.size());
    CHECK(!lib::removeImage("../sample") && QFile::exists(source));
    auto style = item;
    style["previewUrl"] = "file:///fake.png";
    style["scale"] = 2;
    style["x"] = .5;
    style["y"] = -.5;
    image.setText("private", "different metadata");
    CHECK(image.save(source));
    auto twin = lib::importImage(source);
    CHECK(twin.value("id") != id);
    const QString twinId = twin.value("id").toString();
    image.fill(Qt::blue);
    CHECK(image.save(source));
    const auto path = lib::render(style);
    const auto png = lib::detail::load(path, 8388608);
    CHECK(!png.isEmpty() && QFileInfo(path).isAbsolute());
    CHECK(QFileInfo(path).fileName() == "aurora-" + lib::detail::sha(png) + ".png");
    CHECK(png.at(24) == 8 && png.at(25) == 2 && !png.contains("local only"));
    QImage out(path);
    CHECK(out.size() == QSize(800, 450) && out.pixelColor(0, 0) == Qt::red && out.pixelColor(799, 449) == Qt::red);
    const auto other = lib::render(item);
    CHECK(other != path && QImage(other).pixelColor(0, 0) == Qt::black);
    CHECK(lib::render(twin) == other && lib::removeImage(twinId) && QFile::exists(other));
    CHECK(lib::saved(first) == fallback);
    CHECK(lib::commit(first, style) && lib::commit(second, preset));
    CHECK(lib::saved(first).value("previewUrl") == item.value("previewUrl"));
    QFile cache(path);
    CHECK(cache.open(QIODevice::ReadWrite));
    CHECK(cache.setFileTime(QDateTime::currentDateTimeUtc().addDays(-1), QFileDevice::FileModificationTime));
    cache.close();
    const auto modified = QFileInfo(path).lastModified();
    CHECK(QProcess::execute(app.applicationFilePath(), {"check", path}) == 0);
    CHECK(QFileInfo(path).lastModified() == modified);
    CHECK(lib::detail::store(path, "bad") && lib::render(style) == path && lib::detail::load(path, 8388608) == png);
    auto invalid = style;
    invalid["scale"] = 4;
    CHECK(!lib::commit(first, invalid) && lib::render(invalid).isEmpty());
    invalid = style;
    invalid["x"] = std::numeric_limits<double>::infinity();
    CHECK(!lib::commit(first, invalid) && lib::render(invalid).isEmpty());
    CHECK(lib::detail::store(lib::detail::pathFor(id + ".source"), "bad") && lib::render(style).isEmpty());
    CHECK(lib::removeImage(id) && !QFile::exists(preview) && QImage(source).pixelColor(0, 0) == Qt::blue);
    CHECK(!QFile::exists(path) && !QFile::exists(other));
    CHECK(lib::saved(first) == fallback && lib::saved(second) == preset && lib::items().isEmpty());

    QImage noise(3840, 2160, QImage::Format_RGB32);
    noise.fill(Qt::green);
    CHECK(noise.save(source));
    const auto solid = lib::importImage(source);
    CHECK(QImage(lib::render(solid)).size() == noise.size());
    CHECK(lib::removeImage(solid.value("id").toString()));

    if (QImageReader::supportedImageFormats().contains("jpeg")) {
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        CHECK(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "JPEG"));
        buffer.close();
        // Minimal little-endian EXIF orientation 6 (90 degrees clockwise).
        jpeg.insert(2, QByteArray::fromHex("ffe1002245786966000049492a0008000000010012010300010000000600000000000000"));
        CHECK(lib::detail::store(source, jpeg));
        const auto rotated = lib::importImage(source);
        CHECK(rotated.value("aspect").toDouble() == 900.0 / 1600);
        const QImage oriented(QUrl(rotated.value("previewUrl").toString()).toLocalFile());
        CHECK(oriented.size() == QSize(900, 1600).scaled(1920, 1080, Qt::KeepAspectRatio));
        CHECK(!lib::render(rotated).isEmpty() && lib::removeImage(rotated.value("id").toString()));
        std::puts("JPEG orientation passed.");
    }
    QRandomGenerator rng(123);
    for (int y = 0; y < noise.height(); ++y) {
        auto pixels = reinterpret_cast<QRgb *>(noise.scanLine(y));
        for (int x = 0; x < noise.width(); ++x) pixels[x] = rng.generate() | 0xff000000u;
    }
    CHECK(noise.save(source));
    const auto noisy = lib::importImage(source);
    const auto reduced = lib::render(noisy);
    const QImage result(reduced);
    CHECK(!result.isNull() && result.width() < 3840 && result.width() * 9 == result.height() * 16);
    CHECK(QFileInfo(reduced).size() <= 8388608);
    std::printf("High entropy output %d x %d, %lld bytes.\n",
          result.width(), result.height(), static_cast<long long>(QFileInfo(reduced).size()));
    CHECK(lib::removeImage(noisy.value("id").toString()));
    CHECK(QFile::remove(lib::detail::hostFile(first)) && QFile::remove(lib::detail::hostFile(second)));
    CHECK(QDir().rmdir(dir));
    std::puts("Privacy library passed.");
    return 0;
}
