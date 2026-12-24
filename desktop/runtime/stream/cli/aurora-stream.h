#pragma once

#include <QtGlobal>
#include <QStringList>

class QGuiApplication;
class QString;
class StreamingPreferences;

#if defined(Q_OS_WIN32)
int prepareAuroraWindowsStream();
bool startAuroraWindowsStream(QGuiApplication& app, const QString& host, const QString& appName,
                              StreamingPreferences* preferences);
#elif defined(Q_OS_DARWIN)
int runAuroraMacStream(QGuiApplication& app, QStringList arguments,
                      StreamingPreferences* preferences);
#endif
