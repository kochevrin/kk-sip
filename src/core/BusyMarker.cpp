#include "core/BusyMarker.h"

#include <QDir>
#include <QCoreApplication>
#include <QFile>

namespace BusyMarker {

QString path()
{
    QString dir = qEnvironmentVariable("KKSIP_BUSY_DIR");
#ifdef Q_OS_WIN
    if (dir.isEmpty() && qEnvironmentVariableIsSet("ProgramData"))
        dir = qEnvironmentVariable("ProgramData") + QStringLiteral("/kk-sip/busy");
#endif
    QString user = qEnvironmentVariable("USERNAME");
    if (user.isEmpty())
        user = qEnvironmentVariable("USER");
    if (dir.isEmpty() || user.isEmpty() || !QDir(dir).exists())
        return {};
    return QDir(dir).filePath(user.toLower());
}

void set(bool busy)
{
    const QString file = path();
    if (file.isEmpty())
        return;
    if (!busy) {
        QFile::remove(file);
        return;
    }
    if (QFile::exists(file))
        return;
    QFile f(file);
    if (f.open(QIODevice::WriteOnly))
        f.write(QByteArray::number(QCoreApplication::applicationPid()));
}

} // namespace BusyMarker
