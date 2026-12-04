// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QString>
#include <QWinEventNotifier>

namespace Aurora::Host {

class HostServiceProvisioner final : public QObject
{
    Q_OBJECT

public:
    enum class Mode { Install, Migrate, OfferMigration, Remove };

    explicit HostServiceProvisioner(QString applicationDirectory);
    ~HostServiceProvisioner() override;
    bool available() const;
    bool portablePackage() const;
    bool start(Mode mode, bool &cancelled, QString &error);
    // This is an offer check only. Setup revalidates the original-user files during migration.
    static bool canOfferMigration(const QString &profileDirectory);

signals:
    void finished(bool success, bool cancelled, const QString &message);

private:
    QString executable() const;
    const QString applicationDirectory_;
    QWinEventNotifier process_;
};

} // namespace Aurora::Host
