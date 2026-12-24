// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "AuroraPrivacyArtwork.h"
#include "aurora_session.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>
#include <QVariant>

namespace AuroraPrivacyLibrary {
namespace detail {
using namespace AuroraPrivacyArtwork;

inline QString sha(const QByteArray &bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

inline bool validId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return id.size() == 64 && pattern.match(id).hasMatch();
}

// GenericDataLocation is independent of the application and organization names.
inline QString directory()
{
    QString path = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (!QDir::isAbsolutePath(path)) return {};
    for (const auto &part : {QStringLiteral("Aurora"), QStringLiteral("PrivacyLibrary")}) {
        path = QDir(path).filePath(part);
        if (QFileInfo(path).isSymLink()) return {};
    }
    return path;
}

inline QString pathFor(const QString &leaf)
{
    const auto dir = directory();
    if (dir.isEmpty()) return {};
    const auto path = QDir(dir).filePath(leaf);
    return QFileInfo(path).isSymLink() ? QString() : path;
}

inline bool regular(const QString &path, qint64 limit)
{
    if (path.isEmpty()) return false;
    const QFileInfo info(path);
    return info.isFile() && !info.isSymLink() && info.size() > 0 && info.size() <= limit;
}

inline QByteArray load(const QString &path, qint64 limit)
{
    QFile input(path);
    if (!regular(path, limit) || !input.open(QIODevice::ReadOnly)) return {};
    const auto bytes = input.read(limit + 1);
    if (input.error() != QFile::NoError || bytes.size() > limit || bytes.size() != input.size()) return {};
    return bytes;
}

inline bool store(const QString &path, const QByteArray &data)
{
    if (path.isEmpty() || data.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(data) == data.size() && out.commit();
}

inline QVariantMap json(const QString &path)
{
    return QJsonDocument::fromJson(load(path, 16384)).object().toVariantMap();
}

inline bool saveJson(const QString &path, const QVariantMap &values)
{
    return store(path, QJsonDocument(QJsonObject::fromVariantMap(values)).toJson(QJsonDocument::Compact));
}

inline bool validSize(QSize size)
{
    return !size.isEmpty() && qint64(size.width()) * size.height() <= MaxSourcePixels;
}

inline QImage decode(const QByteArray &bytes)
{
    QBuffer buffer;
    buffer.setData(bytes);
    if (!buffer.open(QIODevice::ReadOnly)) return {};
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const auto format = reader.format();
    if ((format != "jpeg" && format != "png" && format != "webp") || !validSize(reader.size())) return {};
    auto image = reader.read();
    if (!validSize(image.size())) return {};
    image.setDevicePixelRatio(1);
    return image;
}

// Both preview and transfer use oriented pixels composited on black, without source metadata.
inline QByteArray encode(const QImage &image, const QRect &from, QSize size)
{
    QImage opaque(size, QImage::Format_RGB32);
    if (opaque.isNull()) return {};
    opaque.fill(Qt::black);
    {
        QPainter painter(&opaque);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(opaque.rect(), image, from);
    }
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !opaque.save(&buffer, "PNG")) return {};
    return bytes;
}

inline QVariantMap item(const QString &id, QSize *dimensions = nullptr)
{
    if (!validId(id)) return {};
    const auto meta = json(pathFor(id + QStringLiteral(".json")));
    const QSize size(meta.value(QStringLiteral("width")).toInt(), meta.value(QStringLiteral("height")).toInt());
    const auto preview = pathFor(id + QStringLiteral(".preview.png"));
    if (!validSize(size) || !regular(pathFor(id + QStringLiteral(".source")), MaxImportBytes)
        || !regular(preview, MaxEncodedBytes)) return {};
    if (dimensions) *dimensions = size;
    return {{QStringLiteral("kind"), QStringLiteral("custom")}, {QStringLiteral("id"), id},
            {QStringLiteral("name"), meta.value(QStringLiteral("name")).toString()},
            {QStringLiteral("previewUrl"), QUrl::fromLocalFile(preview).toString(QUrl::FullyEncoded)},
            {QStringLiteral("aspect"), double(size.width()) / size.height()},
            {QStringLiteral("scale"), 1.0}, {QStringLiteral("x"), 0.0}, {QStringLiteral("y"), 0.0}};
}

// Only persist the selection. Never use caller-supplied paths, names or dimensions.
inline QVariantMap selection(const QVariantMap &style, QRect *crop = nullptr, QSize *source = nullptr,
                             bool includePreview = false)
{
    const auto kind = style.value(QStringLiteral("kind")).toString();
    const auto id = style.value(QStringLiteral("id")).toString();
    QVariantMap result{{QStringLiteral("kind"), kind}, {QStringLiteral("id"), id}};
    if (!crop && kind == QStringLiteral("preset") && !id.contains(QChar::Null)
        && aurora_privacy_preset_number(id.toUtf8().constData())) return result;
    QSize size;
    if (kind != QStringLiteral("custom")) return {};
    const auto entry = item(id, &size);
    if (entry.isEmpty()) return {};
    if (includePreview) result = entry;
    double values[3];
    int i = 0;
    for (const auto &key : {QStringLiteral("scale"), QStringLiteral("x"), QStringLiteral("y")}) {
        bool ok = false;
        const auto value = style.value(key, i == 0 ? 1.0 : 0.0).toDouble(&ok);
        if (!ok) return {};
        values[i++] = value;
        result.insert(key, value);
    }
    int r[4];
    if (!aurora_privacy_crop(size.width(), size.height(), values[0], values[1], values[2], r)) return {};
    if (crop) *crop = QRect(r[0], r[1], r[2], r[3]);
    if (source) *source = size;
    return result;
}

inline QString hostFile(const QString &hostId)
{
    return hostId.trimmed().isEmpty() ? QString() : pathFor(sha(hostId.toUtf8()) + QStringLiteral(".style"));
}
} // namespace detail

inline QString renderedPath(const QString &digest)
{
    if (!detail::validId(digest)) return {};
    return detail::pathFor(QStringLiteral("aurora-") + digest + QStringLiteral(".png"));
}

inline QVariantList items()
{
    QVariantList list;
    const auto dir = detail::directory();
    if (dir.isEmpty()) return list;
    const auto names = QDir(dir).entryList({QStringLiteral("*.json")}, QDir::Files | QDir::NoSymLinks, QDir::Time);
    for (const auto &name : names) {
        const auto entry = detail::item(QFileInfo(name).completeBaseName());
        if (!entry.isEmpty()) list.append(entry);
    }
    return list;
}

inline QVariantMap importImage(const QString &absolutePath)
{
    using namespace detail;
    if (!QDir::isAbsolutePath(absolutePath) || absolutePath.contains(QChar::Null)
        || absolutePath.startsWith(QLatin1Char(':'))) return {};
    const auto bytes = load(absolutePath, MaxImportBytes);
    if (bytes.isEmpty()) return {};
    const auto id = sha(bytes);
    const auto image = decode(bytes);
    if (image.isNull()) return {};
    QSize size = image.size();
    if (size.width() > 1920 || size.height() > 1080)
        size = size.scaled(1920, 1080, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    const auto preview = encode(image, image.rect(), size);
    if (preview.isEmpty() || preview.size() > MaxEncodedBytes) return {};
    const auto sourcePath = pathFor(id + QStringLiteral(".source"));
    const auto previewPath = pathFor(id + QStringLiteral(".preview.png"));
    const auto existing = item(id);
    if (!existing.isEmpty() && load(sourcePath, MaxImportBytes) == bytes
        && load(previewPath, MaxEncodedBytes) == preview) return existing;
    // Publish metadata last so a partial import cannot appear in items().
    if (!store(sourcePath, bytes) || !store(previewPath, preview)
        || !saveJson(pathFor(id + QStringLiteral(".json")),
                     {{QStringLiteral("name"), QFileInfo(absolutePath).completeBaseName()},
                      {QStringLiteral("width"), image.width()}, {QStringLiteral("height"), image.height()}}))
        return {};
    return item(id);
}

inline bool removeImage(const QString &id)
{
    if (!detail::validId(id)) return false;
    const auto meta = detail::pathFor(id + QStringLiteral(".json"));
    if (meta.isEmpty() || !QFile::exists(meta)) return false;
    // A Windows image reader may still own the preview. Leave the library entry
    // intact until it can be released, so a retry cannot lose the original.
    const auto preview = detail::pathFor(id + QStringLiteral(".preview.png"));
    if (preview.isEmpty() || (QFile::exists(preview) && !QFile::remove(preview))) return false;
    // Different sources (for example, photos with different EXIF) may share one PNG.
    const QDir dir(QFileInfo(meta).absolutePath());
    QSet<QString> removed, retained;
    const auto indexes = dir.entryList({QStringLiteral("*.crop")}, QDir::Files | QDir::NoSymLinks);
    for (const auto &name : indexes) {
        const auto path = dir.filePath(name);
        const auto hash = QString::fromLatin1(detail::load(path, 64));
        if (name.startsWith(id + QStringLiteral("-v1-"))) {
            QFile::remove(path);
            if (detail::validId(hash)) removed.insert(hash);
        } else {
            retained.insert(hash);
        }
    }
    removed.subtract(retained);
    for (const auto &hash : removed) {
        const auto path = renderedPath(hash);
        if (!path.isEmpty()) QFile::remove(path);
    }
    const auto source = detail::pathFor(id + QStringLiteral(".source"));
    if (source.isEmpty() || (QFile::exists(source) && !QFile::remove(source))) return false;
    return QFile::remove(meta);
}

inline QVariantMap saved(const QString &hostId)
{
    const auto style = detail::selection(detail::json(detail::hostFile(hostId)), nullptr, nullptr, true);
    if (style.isEmpty())
        return {{QStringLiteral("kind"), QStringLiteral("preset")}, {QStringLiteral("id"), QStringLiteral("aurora-gradient")}};
    return style;
}

inline bool commit(const QString &hostId, const QVariantMap &style)
{
    const auto valid = detail::selection(style);
    return !valid.isEmpty() && detail::saveJson(detail::hostFile(hostId), valid);
}

inline QString render(const QVariantMap &style)
{
    using namespace detail;
    QRect crop;
    QSize size;
    const auto valid = selection(style, &crop, &size);
    if (valid.isEmpty()) return {};
    const auto id = valid.value(QStringLiteral("id")).toString();
    const auto bytes = load(pathFor(id + QStringLiteral(".source")), MaxImportBytes);
    if (bytes.isEmpty() || sha(bytes) != id) return {};

    // Index by actual source rectangle, but name the shared PNG by its wire digest.
    const auto key = QStringLiteral("%1-v1-%2-%3-%4-%5.crop")
                         .arg(id).arg(crop.x()).arg(crop.y()).arg(crop.width()).arg(crop.height());
    const auto index = pathFor(key);
    const auto cached = QString::fromLatin1(load(index, 64));
    const auto hit = renderedPath(cached);
    if (!hit.isEmpty()) {
        const auto png = load(hit, MaxEncodedBytes);
        if (png.size() >= 33 && png.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))
            && png.at(24) == 8 && png.at(25) == 2 && sha(png) == cached) {
            QBuffer buffer;
            buffer.setData(png);
            buffer.open(QIODevice::ReadOnly);
            const auto output = QImageReader(&buffer, "png").size();
            if (!output.isEmpty() && output.width() <= MaxImageEdge && output.height() <= 2160
                && output.width() * 9 == output.height() * 16) return hit;
        }
    }
    const auto image = decode(bytes);
    if (image.isNull() || image.size() != size || !image.rect().contains(crop)) return {};
    int units = qBound(1, qMin(crop.width() / 16, crop.height() / 9), MaxImageEdge / 16);
    for (; units > 0; units = units * 3 / 4) {
        const auto png = encode(image, crop, QSize(16 * units, 9 * units));
        if (png.isEmpty()) return {};
        if (png.size() > MaxEncodedBytes) continue;
        const auto hash = sha(png);
        const auto path = renderedPath(hash);
        if (!store(path, png)) return {};
        store(index, hash.toLatin1());
        return path;
    }
    return {};
}
} // namespace AuroraPrivacyLibrary
