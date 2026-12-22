// SPDX-License-Identifier: GPL-3.0-only
// Run on Windows with the native scene graph, not the offscreen software plugin.
#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickView>
#include <QSGRendererInterface>
#include <QTest>

static bool centered(const QImage &image, QQuickItem *label, qreal scale)
{
    // Use only the horizontal extent of the label. Inspect the rendered
    // pixels across the entire bar, independently of the font metrics.
    const int x0 = qRound(label->mapToScene({0, 0}).x() * scale);
    const int x1 = qRound(label->mapToScene({label->width(), 0}).x() * scale);
    int top = image.height(), bottom = -1;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = x0; x < x1; ++x) {
            const auto c = image.pixelColor(x, y);
            if (c.red() < 210 && c.green() < 215 && c.blue() < 225) {
                top = qMin(y, top);
                bottom = y;
                break;
            }
        }
    }
    const int below = image.height() - bottom - 1;
    qInfo() << label->objectName() << top << below;
    return bottom >= top && qAbs(top - below) <= 1;
}

int main(int argc, char **argv)
{
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    QQuickStyle::setStyle("Fusion");
    QQuickView window;
    window.setFlags(Qt::FramelessWindowHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus);
    window.setResizeMode(QQuickView::SizeRootObjectToView);
    window.setSource(QUrl::fromLocalFile(QStringLiteral(TITLE_QML)));
    auto *chrome = window.rootObject();
    if (!chrome) return 2;
    chrome->setProperty("reduceMotion", true);
    chrome->setProperty("phase", 1); // StreamSessionChrome.Connected
    window.resize(960, 100);
    window.show();
    if (!QTest::qWaitForWindowExposed(&window)) return 3;
    auto *name = chrome->findChild<QQuickItem *>("streamDeviceName");
    auto *status = chrome->findChild<QQuickItem *>("connectionStatusLabel");
    if (!name || !status) return 4;
    const auto scale = window.devicePixelRatio();
    qInfo() << "DPR" << scale << "backend" << window.rendererInterface()->graphicsApi();
    const QStringList names = {QStringLiteral("aurora-Chengjindesktop"), QStringLiteral("书房主机"),
        QStringLiteral("Studio PC"), QStringLiteral("小明的 MacBook"), QStringLiteral("chengjinlaptop"),
        QStringLiteral("gj"), QStringLiteral("中文主机工作室gjsuffix"), QStringLiteral("Office"),
        QStringLiteral("Desktop-123"), QStringLiteral("aurora-Chengjind____"), QStringLiteral("aurora-Chengjind电脑"),
        QStringLiteral("aurora-Chengjind➝"), QStringLiteral("WINDOWSWINDOWSWINDOWSgj"),
        QStringLiteral("办公电脑测试123456789gj")};
    bool passed = true;
    for (int n = 0; n < names.size() + 2; ++n) {
        const bool narrow = n == names.size(), full = n > names.size();
        window.resize(narrow ? 530 : 960, 100);
        chrome->setProperty("fullScreen", full);
        chrome->setProperty("revealControls", true);
        chrome->setProperty("deviceName", names.value(n, names.first()));
        QTest::qWait(50);
        const auto pixels = window.grabWindow();
        if (pixels.isNull()) return 5;
        const auto image = pixels.copy(0, 0, qRound(370 * scale), qRound(chrome->property("barHeight").toReal() * scale));
        qInfo() << "sample" << n << "truncated" << name->property("truncated").toBool();
        if (n == 12 && !name->property("truncated").toBool()) return 6;
        if (!centered(image, name, scale)) passed = false;
        if (!centered(image, status, scale)) passed = false;
        if (argc > 1 && !image.save(QStringLiteral("%1-%2-%3.png").arg(QString::fromLocal8Bit(argv[1]))
                                      .arg(qRound(100 * scale)).arg(n))) return 7;
    }
    return passed ? 0 : 1;
}
