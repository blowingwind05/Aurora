// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "../tailscale/Status.h"
#include <QCryptographicHash>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>

// Only presentation data belongs here. Never populate discovery or session state from this file.
class HomePreview {
    QString root;
    QJsonObject saved;
    QString path() const { return QDir(root).filePath("home-preview-v1.json"); }

    static QString owner(const aurora::tailscale::AccountIdentity &account)
    {
        const QJsonArray id{QString::number(account.ownerId), account.nodeId, account.tailnetId};
        return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(id).toJson(QJsonDocument::Compact),
                                                           QCryptographicHash::Sha256).toHex());
    }

    static QString avatar(const QString &value)
    {
        return value.startsWith("data:image/png;base64,") && value.size() <= 128 * 1024 ? value : QString{};
    }

    void store(const QJsonObject &next)
    {
        if (next == saved || root.isEmpty()) return;
        saved = next;
        QSaveFile file(path());
        const auto bytes = QJsonDocument(saved).toJson(QJsonDocument::Compact);
        if (QDir().mkpath(root) && file.open(QIODevice::WriteOnly)) {
            file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
            if (file.write(bytes) == bytes.size()) file.commit();
        }
    }

    QVariantList cards() const
    {
        QVariantList rows;
        const auto entries = saved.value("cards").toArray();
        static const QRegularExpression key("^[0-9A-F]{64}[.]jpg$");
        const QDir covers(QDir(root).filePath("Wallpapers"));
        for (const auto &entry : entries) {
            const auto name = entry.toObject().value("name").toString();
            if (name.isEmpty()) continue;
            const auto file = entry.toObject().value("cover").toString();
            QString cover;
            if (key.match(file).hasMatch() && !QFileInfo(covers.path()).isSymLink()) {
                const QFileInfo image(covers.filePath(file));
                if (image.isFile() && !image.isSymLink()) {
                    auto url = QUrl::fromLocalFile(image.filePath());
                    url.setQuery("revision=" + QString::number(image.lastModified().toMSecsSinceEpoch()));
                    cover = url.toString(QUrl::FullyEncoded);
                }
            }
            rows.append(QVariantMap{{"deviceId", QStringLiteral("preview-%1").arg(rows.size())},
                {"displayName", name}, {"online", false}, {"canConnect", false},
                {"lanAddress", QString{}}, {"tailscaleAddress", QString{}}, {"wallpaperUrl", cover}});
        }
        return rows;
    }

public:
    void load(const QString &directory, bool embedded)
    {
        root = directory;
        saved = {};
        if (root.isEmpty()) return;
        QFile file(path());
        if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return;
        const auto record = QJsonDocument::fromJson(file.readAll()).object();
        if (record.value("embedded").isBool() && record.value("embedded").toBool() == embedded &&
            !record.value("owner").toString().isEmpty())
            saved = record;
    }

    void clear()
    {
        saved = {};
        if (!root.isEmpty()) QFile::remove(path());
    }

    void updateAvatar(const QString &image, QVariantMap &view)
    {
        const auto photo = avatar(image);
        if (!photo.isEmpty() && !saved.isEmpty()) {
            auto next = saved;
            next.insert("avatar", photo);
            store(next);
        }
        view.insert("accountAvatar", photo.isEmpty() ? avatar(saved.value("avatar").toString()) : photo);
    }

    void project(const aurora::tailscale::Status &status, bool embedded, bool warming, QVariantMap &view)
    {
        using aurora::tailscale::BackendState;
        if (status.state == BackendState::NeedsLogin || status.state == BackendState::NeedsApproval ||
            status.state == BackendState::Stopped) {
            if (!saved.isEmpty()) clear();
            view.insert("accountAvatar", QString{});
            return;
        }
        const bool live = status.state == BackendState::Connected && status.account.has_value();
        const auto rows = view.value("devices").toList();
        if (live) {
            const auto id = owner(*status.account);
            if (id != saved.value("owner").toString() || saved.value("embedded").toBool() != embedded)
                saved = {};
            auto next = saved;
            next.insert("owner", id);
            next.insert("embedded", embedded);
            if (!status.displayName.isEmpty() || !status.loginName.isEmpty())
                next.insert("name", status.displayName.isEmpty() ? status.loginName : status.displayName);
            if (!status.loginName.isEmpty()) next.insert("login", status.loginName);
            if (!rows.isEmpty() || !warming) {
                QJsonArray list;
                for (const auto &item : rows) {
                    const auto row = item.toMap();
                    const auto url = QUrl(row.value("wallpaperUrl").toString());
                    list.append(QJsonObject{{"name", row.value("displayName").toString()},
                                            {"cover", url.isLocalFile() ? url.fileName() : QString{}}});
                }
                next.insert("cards", list);
            }
            store(next);
        }
        if (saved.isEmpty()) return;
        view.insert("accountName", saved.value("name").toString());
        view.insert("accountSubtitle", saved.value("login").toString());
        view.insert("accountAvatar", avatar(saved.value("avatar").toString()));
        if (!live || (warming && rows.isEmpty() && !saved.value("cards").toArray().isEmpty())) {
            const auto preview = cards();
            if (!preview.isEmpty()) {
                view.insert("deviceAccess", QStringLiteral("preview"));
                view.insert("devices", preview);
            }
        }
    }
};
