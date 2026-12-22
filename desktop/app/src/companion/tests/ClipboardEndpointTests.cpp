// SPDX-License-Identifier: GPL-3.0-only
#include "ClipboardEndpoint.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <cstdlib>

using namespace Aurora;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"check failed at %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)

struct Board {
    qint64 epoch = 1;
    bool hidden = false;
    int writes = 0;
    std::unique_ptr<QMimeData> value = std::make_unique<QMimeData>();
    Materialize paste;
    ClipboardAccess adapter() {
        return {[this] { return epoch; }, [this] { return value.get(); },
            [this](QMimeData *data) { value.reset(data); ++writes; ++epoch; },
            [this](const QMimeData *) { return hidden; },
            [this](const QList<ClipboardEntry>&, const QByteArray &, Materialize render) {
                ++epoch;
                paste = std::move(render);
                return true;
            }};
    }
    QMimeData *copy() { ++epoch; value = std::make_unique<QMimeData>(); return value.get(); }
};

QJsonObject drain(ClipboardEndpoint &from) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed()<4000) {
        QCoreApplication::processEvents();
        auto frame = from.exchange({});
        if (frame.contains("offer")) return frame;
    }
    return {};
}

int main(int argc,char **argv)
{
    qputenv("QT_QPA_PLATFORM","offscreen");
    QGuiApplication app(argc,argv);
    Board a,b;
    a.value->setText("existing");
    ClipboardEndpoint left(a.adapter()),right(b.adapter());
    CHECK(!left.exchange({}).contains("offer"));
    a.hidden = true;
    a.copy()->setText("sensitive");
    CHECK(!left.exchange({}).contains("offer"));
    a.hidden = false;
    a.copy()->setText(QStringLiteral("Hello 你好"));
    auto ack = right.exchange(left.exchange({}));
    CHECK(ack.contains("applied") && b.value->text() == a.value->text());
    CHECK(!left.exchange(ack).contains("offer"));
    b.copy()->setText("reverse");
    CHECK(left.exchange(right.exchange({})).contains("applied"));
    CHECK(a.value->text()=="reverse");
    QImage small(60,70,QImage::Format_ARGB32);
    small.fill(qRgba(80,140,220,102));
    b.copy()->setImageData(small);
    auto photo = drain(right);
    CHECK(photo["offer"].toObject().contains("inline"));
    CHECK(left.exchange(photo).contains("applied"));
    CHECK(a.value->imageData().value<QImage>().convertToFormat(small.format())==small);
    a.copy()->setImageData(small);
    CHECK(!left.exchange({}).contains("offer"));
    a.copy()->setImageData(small);
    left.exchange({});
    a.copy()->setText("newest");
    CHECK(right.exchange(left.exchange({})).contains("applied"));
    CHECK(b.value->text()=="newest");
    QImage noise(1600,1200,QImage::Format_RGBA8888);
    QRandomGenerator random(100);
    for (int y=0;y<noise.height();++y) random.fillRange(reinterpret_cast<quint32*>(noise.scanLine(y)),noise.width());
    a.copy()->setImageData(noise);
    photo = drain(left);
    CHECK(!photo["offer"].toObject().contains("inline"));
    auto pull = right.exchange(photo);
    CHECK(pull.contains("pull") && right.window()>1);
    int blocks = 0;
    while (right.hasWork()) {
        auto data = left.exchange(pull);
        CHECK(data.contains("chunk") && QJsonDocument(data).toJson().size()<3*1024*1024);
        pull = right.exchange(data);
        CHECK(++blocks<32);
    }
    CHECK(blocks>=3 && pull.contains("applied"));
    CHECK(b.value->imageData().value<QImage>().convertToFormat(noise.format())==noise);
    b.copy()->setImageData(noise);
    CHECK(!right.exchange({}).contains("offer"));
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const auto path = dir.filePath(QStringLiteral("示例.bin"));
    QFile source(path);
    CHECK(source.open(QIODevice::WriteOnly));
    QByteArray bytes(20*1024*1024+108,'x');
    bytes[100] = 0;
    CHECK(source.write(bytes)==bytes.size());
    source.close();
    a.copy()->setUrls({QUrl::fromLocalFile(path)});
    auto offer = left.exchange({});
    CHECK(offer["offer"].toObject()["kind"]=="files");
    CHECK(!QJsonDocument(offer).toJson().contains(dir.path().toUtf8()));
    CHECK(right.exchange(offer).contains("offered"));
    CHECK(!left.hasWork() && !right.hasWork() && b.paste);
    CHECK(!left.exchange({}).contains("chunk"));
    int transferred = 0;
    right.wake = [&] {
        QTimer::singleShot(0,&app,[&] {
            auto req = right.exchange({});
            CHECK(req.contains("pull") && right.window()==16);
            do {
                const auto data = left.exchange(req);
                CHECK(data.contains("chunk"));
                req = right.exchange(data);
                ++transferred;
            } while (right.hasWork());
            CHECK(req.contains("applied"));
        });
    };
    const auto paths = b.paste();
    CHECK(paths.size()==1 && transferred==21);
    QFile received(paths.first());
    CHECK(received.open(QIODevice::ReadOnly) && received.readAll()==bytes);
    received.close();
    CHECK(b.paste()==paths && transferred==21);
    right.cancel();
    CHECK(!QFile::exists(paths.first()) && b.paste().isEmpty());
    std::printf("PASS: two-way text, image, stale copy, %d PNG frames, lazy file, %d file frames and teardown\n",blocks,transferred);
}
