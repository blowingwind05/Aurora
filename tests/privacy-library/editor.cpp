// SPDX-License-Identifier: GPL-3.0-only
#include "../../desktop/runtime/stream/qt-session/AuroraPrivacyEditor.h"
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQuickItem>
#include <QQuickView>
#include <QThread>
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#expr); return 1; } } while(false)

template<class Predicate> bool waitFor(Predicate ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 6000) {
        QCoreApplication::processEvents();
        QThread::msleep(5);
    }
    return ready();
}

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    namespace lib = AuroraPrivacyLibrary;
    const auto production = lib::detail::directory();
    QStandardPaths::setTestModeEnabled(true);
    const auto folder = lib::detail::directory();
    CHECK(!folder.isEmpty() && folder != production && !QFileInfo::exists(folder));
    QQuickView view;
    view.setSource(QUrl::fromLocalFile(QFileInfo("desktop/app/qml/stream/PrivacyScreensaverEditor.qml").absoluteFilePath()));
    CHECK(view.status() == QQuickView::Ready);
    view.setResizeMode(QQuickView::SizeRootObjectToView);
    view.resize(778, 600);
    view.show();
    auto *editor = view.rootObject();
    AuroraPrivacyEditor controller;
    const QString host = "fixture-host";
    controller.host = [host] { return host; };
    QList<QUrl> sent;
    controller.send = [&](const QUrl &url) { sent.append(url); return true; };
    controller.begin(editor, "fixture");
    CHECK(editor->property("savedId").toString() == "aurora-gradient" && sent.isEmpty());
    const auto canSave = [editor] { return editor->property("canSave").toBool(); };
    if (argc == 2) {
        const QVariantMap paper{{"kind","preset"},{"id","aurora-paper"}};
        CHECK(QMetaObject::invokeMethod(editor,"selectStyle",Q_ARG(QVariant,QVariant(paper))));
        CHECK(waitFor(canSave));
        editor->forceActiveFocus(Qt::MouseFocusReason);
        QElapsedTimer delay;
        delay.start();
        waitFor([&]{return delay.elapsed()>350;});
        CHECK(view.grabWindow().save(app.arguments().last()));
    }
    QVariantMap preset{{"kind","preset"},{"id","aurora-blue"}};
    CHECK(QMetaObject::invokeMethod(editor,"selectStyle",Q_ARG(QVariant,QVariant(preset))));
    CHECK(waitFor(canSave));
    CHECK(QMetaObject::invokeMethod(editor,"requestSave"));
    CHECK(sent.size()==1 && sent.first().toString()=="aurora-preset:8");
    controller.result({{"state","saved"}});
    CHECK(lib::saved(host) == preset);
    const auto first = QFileInfo("docs/visual-design/assets/wallpapers/default/mount-fuji.webp").absoluteFilePath();
    const auto second = QFileInfo("docs/visual-design/assets/wallpapers/default/gion-night.webp").absoluteFilePath();
    controller.pick = [&](int id){controller.importFiles(id,{first,second});};
    CHECK(QMetaObject::invokeMethod(editor,"requestImport"));
    CHECK(waitFor([&]{return editor->property("custom").toBool() && canSave();}));
    CHECK(lib::items().size()==2);
    CHECK(QMetaObject::invokeMethod(editor,"setCrop",Q_ARG(QVariant,QVariant(1.25)),
                                   Q_ARG(QVariant,QVariant(0.05)),Q_ARG(QVariant,QVariant(0.0))));
    CHECK(QMetaObject::invokeMethod(editor,"requestSave"));
    CHECK(waitFor([&]{return sent.size()==2;}));
    CHECK(sent.last().isLocalFile() && QFileInfo(sent.last().toLocalFile()).size() > 0);
    controller.result({{"state","failed"}});
    CHECK(lib::saved(host)==preset && canSave());
    CHECK(QMetaObject::invokeMethod(editor,"requestSave"));
    CHECK(waitFor([&]{return sent.size()==3;}));
    CHECK(sent[1]==sent[2]);
    controller.result({{"state","saved"}});
    controller.end();
    controller.begin(editor,"fixture");
    CHECK(sent.size()==3 && editor->property("custom").toBool());
    CHECK(lib::saved(host).value("scale").toDouble()==1.25);
    for (const auto &item : lib::items()) {
        const auto id = item.toMap().value("id").toString();
        CHECK(QMetaObject::invokeMethod(editor, "removeImageRequested", Q_ARG(QString, id)));
        CHECK(waitFor([&]{return !QFileInfo::exists(lib::detail::pathFor(id + ".json"));}));
    }
    controller.end();
    CHECK(QFile::remove(lib::detail::hostFile(host)));
    CHECK(QDir().rmdir(folder));
    return 0;
}
