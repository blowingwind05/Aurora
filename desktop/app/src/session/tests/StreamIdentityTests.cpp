// SPDX-License-Identifier: GPL-3.0-only
#include "StreamIdentity.h"
#include "StreamProcess.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>

using namespace Aurora::Stream;

#define CHECK(condition) do { if (!(condition)) qFatal("%d: %s", __LINE__, #condition); } while (false)

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    CHECK(temp.isValid() && argc == 2);
    const QDir root(temp.path());
    const auto program = root.filePath("AuroraStream.exe");
    CHECK(QFile::copy(app.arguments().at(1), program));
    QFile marker(root.filePath("portable.dat"));
    CHECK(marker.open(QIODevice::WriteOnly));
    marker.close();
    const auto uuid = QStringLiteral("01234567-89ab-cdef-0123-456789abcdef");
#ifdef Q_OS_MACOS
    QSettings settings(root.filePath("moonlight-stream.com/Moonlight.ini"), QSettings::IniFormat);
#else
    QSettings settings(root.filePath("Moonlight Game Streaming Project/Moonlight.ini"), QSettings::IniFormat);
#endif
    const auto pem = [](const QString &name) {
        QFile file(QFileInfo(QString::fromUtf8(__FILE__)).dir().filePath("../../host/tests/tls/" + name));
        CHECK(file.open(QIODevice::ReadOnly));
        return file.readAll();
    };
    const auto cert = pem("other-cert.pem");
    const auto pin = QSslCertificate(cert).digest(QCryptographicHash::Sha256);
    settings.setValue("certificate", cert);
    settings.sync();
    CHECK(pin.size() == 32 && readClientFingerprint(program) == pin);
    CHECK(!readControllerIdentity(program));
    CHECK(hostTrust(program, uuid, pin) == HostTrust::NeedsPairing);
    settings.setValue("key", pem("other-key.pem"));
    settings.setValue("hosts/size", 1);
    settings.setValue("hosts/1/uuid", uuid);
    settings.setValue("hosts/1/srvcert", pem("pinned-cert.pem"));
    settings.sync();
    const auto identity = readControllerIdentity(program);
    CHECK(identity && identity->localCertificate().digest(QCryptographicHash::Sha256) == pin);
    CHECK(!readControllerIdentity(root.filePath("Moonlight.exe")));
    CHECK(hostTrust(program, uuid, pin) == HostTrust::Mismatch);
    CHECK(hostTrust(program, uuid, {}) == HostTrust::Unverified);
    settings.setValue("hostsbackup/size", 1);
    settings.setValue("hostsbackup/1/uuid", uuid);
    settings.setValue("hostsbackup/1/srvcert", cert);
    settings.sync();
    CHECK(hostTrust(program, uuid, pin) == HostTrust::Trusted);
    CHECK(readPin(program, uuid.toUpper()).isEmpty());
    const auto legacy = [&](int code, HostTrust expected) {
        StreamProcess worker;
        std::optional<HostTrust> result;
        qputenv("AURORA_STREAM_TEST_EXIT", QByteArray::number(code));
        CHECK(startLegacyTrustCheck(worker, program, {QHostAddress::LocalHost, 48989, uuid}, &worker, [&](HostTrust value) { result = value; }));
        CHECK(worker.waitForFinished(5000) && result == expected);
        qunsetenv("AURORA_STREAM_TEST_EXIT");
    };
    legacy(0, HostTrust::Trusted);
    legacy(3, HostTrust::Unverified);
    settings.setValue("hostsbackup/size", 2);
    settings.setValue("hostsbackup/2/uuid", uuid);
    settings.sync();
    CHECK(readPin(program, uuid).isEmpty());
    settings.clear();
    settings.sync();
    legacy(3, HostTrust::NeedsPairing);
}
