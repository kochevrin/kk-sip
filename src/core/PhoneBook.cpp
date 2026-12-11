#include "core/PhoneBook.h"

#include "core/MicrosipImport.h"
#include "core/RemoteFile.h"
#include "core/Settings.h"
#include "core/SipUri.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>

namespace PhoneBook {

static QStringList parseCsvLine(const QString &line)
{
    QStringList out;
    QString cur;
    bool quoted = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar ch = line.at(i);
        if (quoted) {
            if (ch == QLatin1Char('"')) {
                if (i + 1 < line.size() && line.at(i + 1) == QLatin1Char('"')) {
                    cur += ch;
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                cur += ch;
            }
        } else if (ch == QLatin1Char('"')) {
            quoted = true;
        } else if (ch == QLatin1Char(',') || ch == QLatin1Char(';')) {
            out << cur.trimmed();
            cur.clear();
        } else {
            cur += ch;
        }
    }
    out << cur.trimmed();
    return out;
}

QList<Contact> readCsv(QIODevice *file)
{
    QList<Contact> found;
    QTextStream in(file);
    while (!in.atEnd()) {
        const QStringList cols = parseCsvLine(in.readLine());
        if (cols.size() < 2)
            continue;
        Contact c{0, cols.at(0), SipUri::cleanNumber(cols.at(1))};
        // Skip a header row like "name,number".
        if (c.number.isEmpty() || c.number.compare(QLatin1String("number"), Qt::CaseInsensitive) == 0)
            continue;
        if (cols.size() > 2) {
            const QString lamp = cols.at(2).toLower();
            c.blf = lamp == QLatin1String("1") || lamp == QLatin1String("yes") || lamp == QLatin1String("true");
        }
        found.append(c);
    }
    return found;
}

QList<Contact> parse(const QByteArray &data)
{
    QByteArray copy = data;
    QBuffer buffer(&copy);
    buffer.open(QIODevice::ReadOnly);
    QByteArray head = data.left(64).trimmed();
    if (head.startsWith("\xEF\xBB\xBF"))
        head = head.mid(3).trimmed();
    if (head.startsWith('<'))
        return MicrosipImport::readContacts(&buffer);
    return readCsv(&buffer);
}

static QString cachePath()
{
    return Settings::instance().dataDir() + QStringLiteral("/shared-contacts");
}

QList<Contact> loadShared(const QString &path)
{
    if (path.isEmpty()) {
        QFile::remove(cachePath()); // the administrator took the phone book away
        return {};
    }
    if (const std::optional<QByteArray> data = RemoteFile::read(path, 16 * 1024 * 1024)) {
        const QList<Contact> found = parse(*data);
        if (!found.isEmpty() || data->trimmed().isEmpty()) {
            QDir().mkpath(Settings::instance().dataDir());
            QSaveFile cache(cachePath());
            if (cache.open(QIODevice::WriteOnly)) {
                cache.write(*data);
                cache.commit();
            }
            return found;
        }
    }
    QFile cache(cachePath());
    if (!cache.open(QIODevice::ReadOnly))
        return {};
    return parse(cache.readAll());
}

QStringList microsipContactFiles()
{
    QStringList dirs;
    if (QStandardPaths::isTestModeEnabled()) {
        if (qEnvironmentVariableIsSet("KKSIP_MICROSIP_DIR"))
            dirs << qEnvironmentVariable("KKSIP_MICROSIP_DIR");
    } else {
#ifdef Q_OS_WIN
        // The installer writes to %APPDATA%, the portable version (also copied by Group
        // Policy) next to itself, usually in %LOCALAPPDATA%.
        dirs << qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/MicroSIP")
             << qEnvironmentVariable("APPDATA") + QStringLiteral("/MicroSIP");
#endif
    }
    QStringList out;
    for (const QString &dir : std::as_const(dirs)) {
        const QString file = QDir(dir).filePath(QStringLiteral("Contacts.xml"));
        if (!dir.isEmpty() && QFile::exists(file) && !out.contains(file))
            out << file;
    }
    return out;
}

int importMicrosipOnce(Database *db)
{
    Settings &settings = Settings::instance();
    if (settings.microsipContactsImported)
        return 0;
    int added = 0;
    for (const QString &path : microsipContactFiles()) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly))
            added += MicrosipImport::mergeContacts(db, MicrosipImport::readContacts(&file)); // skips known numbers
    }
    settings.microsipContactsImported = true;
    settings.save();
    return added;
}

} // namespace PhoneBook
