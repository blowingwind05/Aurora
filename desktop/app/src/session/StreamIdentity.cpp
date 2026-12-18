// SPDX-License-Identifier: GPL-3.0-only
#include "StreamIdentity.h"
#include "StreamProcess.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QSslCertificate>
#include <QSslKey>

#ifdef Q_OS_MACOS
#include <Security/Security.h>
#endif
#include <memory>

namespace Aurora::Stream {
namespace {

constexpr int MaxHosts = 4096;
constexpr int MaxCertificateSize = 65536;
constexpr qint64 MaxPortableSize = 16 * 1024 * 1024;

std::unique_ptr<QSettings> openMoonlightSettings(const QString &executable)
{
    const QFileInfo program(executable);
    if (!program.isAbsolute() || program.fileName().isEmpty() || executable.contains(QChar::Null))
        return {};
#ifdef Q_OS_MACOS
    const auto org = QStringLiteral("moonlight-stream.com");
#else
    const auto org = QStringLiteral("Moonlight Game Streaming Project");
#endif
    const auto app = QStringLiteral("Moonlight");
    const auto directory = program.absoluteDir();
    std::unique_ptr<QSettings> settings;
    if (QFileInfo::exists(directory.filePath(QStringLiteral("portable.dat")))) {
        const QFileInfo ini(directory.filePath(org + QLatin1Char('/') + app + QStringLiteral(".ini")));
        if (!ini.isFile() || ini.size() > MaxPortableSize)
            return {};
        settings = std::make_unique<QSettings>(ini.absoluteFilePath(), QSettings::IniFormat);
    } else {
        settings = std::make_unique<QSettings>(QSettings::NativeFormat, QSettings::UserScope, org, app);
    }
    settings->setFallbacksEnabled(false);
    return settings;
}

QByteArray certificateFingerprint(const QByteArray &pem)
{
    if (pem.isEmpty() || pem.size() > MaxCertificateSize)
        return {};
    const auto certificates = QSslCertificate::fromData(pem, QSsl::Pem);
    if (certificates.size() != 1 || certificates.first().isNull())
        return {};
    return certificates.first().digest(QCryptographicHash::Sha256);
}

QSslKey controllerKey(const QByteArray &pem)
{
    QSslKey key(pem, QSsl::Rsa);
#ifdef Q_OS_MACOS
    // Older Secure Transport backends accept RSA PKCS#1, while Moonlight saves PKCS#8.
    if (key.isNull()) {
        const auto input = CFDataCreateWithBytesNoCopy(nullptr, reinterpret_cast<const UInt8 *>(pem.constData()),
                                                       pem.size(), kCFAllocatorNull);
        if (!input) return {};
        SecExternalFormat format = kSecFormatUnknown;
        SecExternalItemType type = kSecItemTypePrivateKey;
        CFArrayRef items = nullptr;
        const auto status = SecItemImport(input, nullptr, &format, &type, 0, nullptr, nullptr, &items);
        CFRelease(input);
        if (status == errSecSuccess && items && CFArrayGetCount(items) == 1) {
            const auto entry = CFArrayGetValueAtIndex(items, 0);
            if (CFGetTypeID(entry) == SecKeyGetTypeID()) {
                auto native = static_cast<SecKeyRef>(const_cast<void *>(entry));
                if (const auto der = SecKeyCopyExternalRepresentation(native, nullptr)) {
                    const auto bytes = QByteArray::fromRawData(reinterpret_cast<const char *>(CFDataGetBytePtr(der)),
                                                               int(CFDataGetLength(der)));
                    key = QSslKey(bytes, QSsl::Rsa, QSsl::Der);
                    CFRelease(der);
                }
            }
        }
        if (items) CFRelease(items);
    }
#endif
    return key;
}

} // namespace

QByteArray readPin(const QString &executable, const QString &hostId)
{
    auto settings = openMoonlightSettings(executable);
    if (!settings)
        return {};

    // Moonlight restores a nonempty backup before consulting its main host array.
    int count = settings->beginReadArray(QStringLiteral("hostsbackup"));
    if (!count) {
        settings->endArray();
        count = settings->beginReadArray(QStringLiteral("hosts"));
    }
    if (count <= 0 || count > MaxHosts)
        return {};

    bool found = false;
    QByteArray pem;
    for (int index = 0; index < count; ++index) {
        settings->setArrayIndex(index);
        const auto id = settings->value(QStringLiteral("uuid"));
        if (id.userType() != QMetaType::QString || id.toString() != hostId)
            continue;
        if (found)
            return {};
        found = true;
        const auto value = settings->value(QStringLiteral("srvcert"));
        if (value.userType() != QMetaType::QByteArray)
            return {};
        pem = value.toByteArray();
    }
    settings->endArray();
    if (settings->status() != QSettings::NoError)
        return {};
    return certificateFingerprint(pem);
}

std::optional<QSslConfiguration> readControllerIdentity(const QString &executable)
{
    if (!isBundledStreamRuntime(executable))
        return {};
    auto settings = openMoonlightSettings(executable);
    if (!settings)
        return {};
    const auto cert = settings->value(QStringLiteral("certificate")).toByteArray();
    const auto key = settings->value(QStringLiteral("key")).toByteArray();
    if (settings->status() != QSettings::NoError || key.isEmpty() || key.size() > MaxCertificateSize ||
        certificateFingerprint(cert).isEmpty())
        return {};
    auto identity = QSslConfiguration::defaultConfiguration();
    identity.setLocalCertificate(QSslCertificate(cert));
    identity.setPrivateKey(controllerKey(key));
    if (identity.privateKey().isNull())
        return {};
    return identity;
}

QByteArray readClientFingerprint(const QString &executable)
{
    if (!isBundledStreamRuntime(executable))
        return {};
    auto settings = openMoonlightSettings(executable);
    if (!settings)
        return {};
    const auto pem = settings->value(QStringLiteral("certificate"));
    if (settings->status() != QSettings::NoError || pem.userType() != QMetaType::QByteArray)
        return {};
    return certificateFingerprint(pem.toByteArray());
}

HostTrust hostTrust(const QString &executable, const QString &hostId, const QByteArray &expected)
{
    if (!isBundledStreamRuntime(executable) || expected.size() != 32 || hostId.trimmed().isEmpty()
        || hostId.size() > 128 || hostId.contains(QChar::Null) || !QFileInfo(executable).isAbsolute())
        return HostTrust::Unverified;
    const auto pin = readPin(executable, hostId);
    if (pin.isEmpty())
        return HostTrust::NeedsPairing;
    return pin == expected ? HostTrust::Trusted : HostTrust::Mismatch;
}

bool startLegacyTrustCheck(StreamProcess &worker, const QString &executable, const Route &route,
                           QObject *context, std::function<void(HostTrust)> done)
{
    Request request;
    request.operation = Operation::List;
    request.route = route;
    const auto command = makeCommand(executable, request);
    if (!command.command)
        return false;
    QObject::connect(&worker, &QProcess::readyReadStandardOutput, &worker, [&worker] { worker.readAllStandardOutput(); });
    QObject::connect(&worker, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), context,
                     [done, executable, id = route.hostId](int code, QProcess::ExitStatus status) {
        if (status == QProcess::NormalExit && code == 0)
            done(HostTrust::Trusted);
        else
            done(readPin(executable, id).isEmpty() ? HostTrust::NeedsPairing : HostTrust::Unverified);
    });
    QObject::connect(&worker, &QProcess::errorOccurred, context, [done](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            done(HostTrust::StartFailed);
    });
    return worker.launch(*command.command);
}

} // namespace Aurora::Stream
