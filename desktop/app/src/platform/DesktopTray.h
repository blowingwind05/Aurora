// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QObject>
#ifdef Q_OS_MACOS
#include <memory>
#else
#include <QMenu>
#include <QSystemTrayIcon>
#endif

class DesktopTray final : public QObject
{
    Q_OBJECT

public:
    DesktopTray();
    ~DesktopTray() override;
    bool initialize();
    bool isAvailable() const;
    bool isVisible() const;
    void setVisible(bool visible);

signals:
    void openRequested();
    void settingsRequested();
    void quitRequested();

private:
#ifdef Q_OS_MACOS
    struct MacTray;
    std::unique_ptr<MacTray> macTray;
#else
    QMenu menu;
    QSystemTrayIcon tray;
#endif
};
