// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AuroraNativePalette.h"

#include "AuroraPrivacyEditor.h"
#include <QQuickItem>
#include <QQuickView>

class AuroraMacPrivacyAppearanceView final : public QQuickView {
    Q_OBJECT

public:
    explicit AuroraMacPrivacyAppearanceView(const QUrl& source)
    {
        setFlags(Qt::SubWindow);
        setResizeMode(SizeRootObjectToView);
        setColor(Aurora::NativePalette::clear);
        setSource(source);
        if (auto* editor = rootObject())
            connect(editor, SIGNAL(closeRequested()), this, SLOT(closeEditor()));
    }

    AuroraPrivacyEditor controller;
    std::function<void()> onClose;

private slots:
    void closeEditor() { if (onClose) onClose(); }
};
