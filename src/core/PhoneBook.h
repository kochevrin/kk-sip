#pragma once

#include "core/Database.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

class QIODevice;

// Phone book files: the CSV the Contacts tab imports and exports, MicroSIP's
// Contacts.xml, and the administrator's shared phone book (policy ContactsFile,
// docs/provisioning.md).
namespace PhoneBook {

// "name,number[,blf]" per line (comma or semicolon), quotes as in Excel. A header row
// ("name,number") is skipped; a third column of 1/yes/true turns on the busy lamp.
QList<Contact> readCsv(QIODevice *file);

// A whole file, CSV or MicroSIP XML, told apart by its content.
QList<Contact> parse(const QByteArray &data);

// The shared phone book at `path` (empty = none). Read at every start, 3 seconds at most
// to reach it; the last good copy is kept in the user's data folder for starts away from
// the office. Without the file and without a copy: no shared contacts.
QList<Contact> loadShared(const QString &path);

// MicroSIP's own Contacts.xml files on this computer (Windows: %LOCALAPPDATA%\MicroSIP and
// %APPDATA%\MicroSIP; tests: KKSIP_MICROSIP_DIR), those that exist.
QStringList microsipContactFiles();

// Once per user: takes over MicroSIP's contacts whose numbers are neither the user's own
// nor in the shared phone book. Returns how many were added.
int importMicrosipOnce(Database *db);

} // namespace PhoneBook
