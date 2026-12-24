// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "AuroraPrivacyLibrary.h"
#include <QCoreApplication>
#include <QJSValue>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <functional>
#include <utility>

// Both desktop launchers use the same library, editor and asynchronous preparation.
// The platform owns the file picker and the active paired session.
class AuroraPrivacyEditor final : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    std::function<QString()> host;
    std::function<void(int)> pick;
    std::function<bool(const QUrl &)> send;

    Q_INVOKABLE void begin(QObject *view, const QString &name) {
        end();
        if (!view || !host) return;
        editor_ = view;
        device_ = host();
        connect(view, SIGNAL(importRequested(int)), this, SLOT(importRequested(int)));
        connect(view, SIGNAL(filesDropped(QVariant)), this, SLOT(filesDropped(QVariant)));
        connect(view, SIGNAL(removeImageRequested(QString)), this, SLOT(removeImage(QString)));
        connect(view, SIGNAL(saveRequested(int,QVariant)), this, SLOT(saveRequested(int,QVariant)));
        refresh();
        const auto style = AuroraPrivacyLibrary::saved(device_);
        QMetaObject::invokeMethod(view, "beginEdit", Q_ARG(QVariant, QVariant(name)),
            Q_ARG(QVariant, QVariant(style)), Q_ARG(QVariant, QVariant()));
        QMetaObject::invokeMethod(view, "focusEditor");
    }

    Q_INVOKABLE void end() {
        ++generation_;
        if (editor_) {
            disconnect(editor_, nullptr, this, nullptr);
            QMetaObject::invokeMethod(editor_, "endEdit");
            editor_.clear();
        }
        pending_ = 0;
        submitted_.clear();
    }

    void result(const QVariantMap &reply) {
        if (!pending_) return;
        const auto state = reply.value("state").toString();
        if (state == "saved") finish(true);
        else if (state == "failed" || state == "unsupported" || state == "unconfirmed") finish(false);
    }

    void importFiles(int request, const QStringList &paths) {
        if (!editor_) return;
        if (paths.isEmpty()) return imported(request, {});
        background([paths] {
            QVariantMap first;
            for (const auto &path : paths) {
                const auto item = AuroraPrivacyLibrary::importImage(path);
                if (first.isEmpty()) first = item;
            }
            return first;
        }, [this, request](const QVariantMap &item) { imported(request, item); });
    }

private:
    QPointer<QObject> editor_;
    QString device_;
    unsigned generation_ = 0;
    int pending_ = 0;
    QVariantMap submitted_;

    static QVariant unpack(const QVariant &v) {
        return v.userType() == qMetaTypeId<QJSValue>() ? v.value<QJSValue>().toVariant() : v;
    }

    template<typename Work, typename Done>
    void background(Work work, Done done) {
        const QPointer<AuroraPrivacyEditor> guard(this);
        const auto epoch = generation_;
        QThreadPool::globalInstance()->start([guard, epoch, work, done] {
            const auto value = work();
            QMetaObject::invokeMethod(QCoreApplication::instance(), [guard, epoch, done, value] {
                if (guard && guard->editor_ && guard->generation_ == epoch) done(value);
            }, Qt::QueuedConnection);
        });
    }

    void refresh() { editor_->setProperty("library", AuroraPrivacyLibrary::items()); }

    void imported(int request, const QVariantMap &item) {
        refresh();
        if (!request) {
            if (!item.isEmpty()) QMetaObject::invokeMethod(editor_, "selectStyle", Q_ARG(QVariant, QVariant(item)));
        } else if (!item.isEmpty()) {
            QMetaObject::invokeMethod(editor_, "provideImport", Q_ARG(QVariant, QVariant(request)),
                                      Q_ARG(QVariant, QVariant(item)));
        } else {
            QMetaObject::invokeMethod(editor_, "finishImport", Q_ARG(QVariant, QVariant(request)),
                                      Q_ARG(QVariant, QVariant(QString())));
        }
    }

    void submit(const QUrl &url) {
        if (url.isEmpty() || !send || host() != device_ || !send(url)) finish(false);
    }

    void finish(bool success) {
        if (!pending_ || !editor_) return;
        const int request = std::exchange(pending_, 0);
        const auto style = std::exchange(submitted_, {});
        if (success) success = AuroraPrivacyLibrary::commit(device_, style);
        QMetaObject::invokeMethod(editor_, "finishDesktopSave", Q_ARG(QVariant, QVariant(request)),
            Q_ARG(QVariant, QVariant(success)), Q_ARG(QVariant, QVariant(style)));
    }

private slots:
    void importRequested(int request) { if (pick) pick(request); }
    void filesDropped(const QVariant &urls) {
        QStringList files;
        for (const auto &v : unpack(urls).toList()) {
            const auto url = v.toUrl();
            if (url.isLocalFile()) files.append(url.toLocalFile());
        }
        importFiles(0, files);
    }
    void removeImage(const QString &id) {
        if (AuroraPrivacyLibrary::removeImage(id)) return refresh();
        // A just-selected thumbnail can still be decoding on the Qt image thread.
        QTimer::singleShot(250, this, [this, id] {
            if (AuroraPrivacyLibrary::removeImage(id) && editor_) refresh();
        });
    }
    void saveRequested(int request, const QVariant &data) {
        if (!editor_ || pending_) return;
        pending_ = request;
        submitted_ = unpack(data).toMap();
        const auto kind = submitted_.value("kind").toString();
        if (kind == "preset") {
            const auto id = aurora_privacy_preset_number(submitted_.value("id").toString().toLatin1().constData());
            if (!id) return finish(false);
            return submit(QUrl(QStringLiteral("aurora-preset:%1").arg(id)));
        }
        if (kind != "custom") return finish(false);
        background([style = submitted_] { return AuroraPrivacyLibrary::render(style); },
                   [this, request](const QString &path) {
            if (pending_ == request) submit(QUrl::fromLocalFile(path));
        });
    }
};
