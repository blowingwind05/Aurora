// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QQuickItem>
#include <QQuickView>
#include <QVariantMap>

#include <array>
#include <functional>

namespace AuroraMacSessionSafety {

struct Option {
    const char* name;
    const char* value;
    const char* available;
    const char* enable;
    const char* disable;
};

inline constexpr std::array<Option, 3> Options{{
    {"lock-on-end", "lockOnEnd", "lockAvailable", "lock-on", "lock-off"},
    {"mute", "muted", "muteAvailable", "mute-on", "mute-off"},
    {"restore-audio", "restoreAudio", "keepMutedAvailable", "restore-on", "restore-off"},
}};

inline QVariantMap confirmedSnapshot(const QByteArray& reply)
{
    if (reply.size() != 14 || !reply.startsWith("ok ")) return {};
    for (int offset = 3; offset < reply.size(); offset += 2) {
        if ((reply[offset] != '0' && reply[offset] != '1') ||
            (offset + 1 < reply.size() && reply[offset + 1] != ' ')) return {};
    }
    return {
        {QStringLiteral("muted"), reply[3] == '1'},
        {QStringLiteral("restoreAudio"), reply[5] == '1'},
        {QStringLiteral("lockOnEnd"), reply[7] == '1'},
        {QStringLiteral("muteAvailable"), reply[9] == '1'},
        {QStringLiteral("keepMutedAvailable"), reply[11] == '1'},
        {QStringLiteral("lockAvailable"), reply[13] == '1'},
    };
}

} // namespace AuroraMacSessionSafety

class AuroraMacTitleBarView final : public QQuickView {
    Q_OBJECT

public:
    explicit AuroraMacTitleBarView(const QUrl& source)
    {
        setFlags(Qt::SubWindow);
        setResizeMode(SizeRootObjectToView);
        setColor(QColor(0xed, 0xf1, 0xf8));
        setSource(source);
        if (auto* chrome = rootObject()) {
            controls = chrome->findChild<QQuickItem*>(QStringLiteral("controlCenter"));
            statusButton = chrome->findChild<QQuickItem*>(QStringLiteral("connectionStatus"));
            displayGroup = chrome->findChild<QQuickItem*>(QStringLiteral("streamDisplayGroup"));
            connect(chrome, SIGNAL(nativePanelRequested(QString,bool)), this, SLOT(openPanel(QString,bool)));
            connect(chrome, SIGNAL(displayRequested(QString)), this, SLOT(selectDisplay(QString)));
            connect(chrome, SIGNAL(createDisplayRequested()), this, SLOT(createDisplay()));
            connect(chrome, SIGNAL(removeDisplayRequested(QString)), this, SLOT(removeDisplay(QString)));
            connect(chrome, SIGNAL(sessionSafetyRequested(QString,bool)),
                    this, SLOT(requestSessionSafety(QString,bool)));
        }
    }

    bool ready() const { return status() == QQuickView::Ready && controls && statusButton; }

    bool hasButtonAt(const QPointF& scenePoint) const
    {
        return hit(controls, scenePoint) || hit(statusButton, scenePoint) ||
            (displayGroup && rootObject()->property("displayControls").toBool() && hit(displayGroup, scenePoint));
    }

    QRectF controlsRect() const { return itemRect(controls); }
    QRectF connectionRect() const { return itemRect(statusButton); }

    QRectF activeDisplayTabRect() const
    {
        auto* chrome = rootObject();
        auto* strip = chrome ? chrome->findChild<QQuickItem*>(QStringLiteral("displayStrip")) : nullptr;
        auto* tab = strip ? activeTabShape(strip) : nullptr;
        if (!tab || !strip || !tab->isVisible() || !strip->isVisible()) return {};
        return itemRect(tab).intersected(itemRect(strip));
    }

    void setSelectedPanel(const QString& kind)
    {
        if (auto* chrome = rootObject()) chrome->setProperty("panelKind", kind);
    }

    void setSessionSafety(const QVariantMap& snapshot)
    {
        if (auto* chrome = rootObject()) chrome->setProperty("sessionSafetySnapshot", snapshot);
    }

    void focusControls() { QMetaObject::invokeMethod(rootObject(), "focusNativeControls"); }

    void clearKeyboardFocus()
    {
        if (auto* chrome = rootObject()) chrome->forceActiveFocus(Qt::OtherFocusReason);
    }

    std::function<void(bool)> onControls;
    std::function<void(const QRectF&)> onConnection;
    std::function<void(const QRectF&)> onDisplays;
    std::function<void(const QString&, const QString&)> onDisplayAction;
    std::function<void(const QString&, bool)> onSessionSafety;

private slots:
    void openPanel(const QString& kind, bool keyboard)
    {
        if (kind == QStringLiteral("controls") && onControls) onControls(keyboard);
        if (kind == QStringLiteral("connection") && onConnection) onConnection(connectionRect());
        if (kind == QStringLiteral("displays") && onDisplays) onDisplays(itemRect(displayGroup));
    }

    void selectDisplay(const QString& id)
    {
        if (onDisplayAction) onDisplayAction(QStringLiteral("select"), id);
    }

    void createDisplay()
    {
        if (onDisplayAction) onDisplayAction(QStringLiteral("create"), {});
    }

    void removeDisplay(const QString& id)
    {
        if (onDisplayAction) onDisplayAction(QStringLiteral("remove"), id);
    }

    void requestSessionSafety(const QString& option, bool enabled)
    {
        if (onSessionSafety) onSessionSafety(option, enabled);
    }

private:
    static QQuickItem* activeTabShape(QQuickItem* item)
    {
        // Repeater delegates are visual descendants and need not be QObject descendants.
        if (item->objectName() == QLatin1String("activeDisplayTabShape")) return item;
        for (auto* child : item->childItems()) {
            if (auto* shape = activeTabShape(child)) return shape;
        }
        return nullptr;
    }

    static QRectF itemRect(const QQuickItem* item)
    {
        return item ? item->mapRectToScene(QRectF(0, 0, item->width(), item->height())) : QRectF();
    }

    static bool hit(const QQuickItem* item, const QPointF& point)
    {
        return item && item->isVisible() && item->isEnabled() && item->contains(item->mapFromScene(point));
    }

    QQuickItem* controls = nullptr;
    QQuickItem* statusButton = nullptr;
    QQuickItem* displayGroup = nullptr;
};
