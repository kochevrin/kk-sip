#pragma once

#include <QByteArray>
#include <QString>

#include <optional>

namespace RemoteFile {

// The start of a file on the administrator's share (a password file, the shared phone
// book), at most `maxBytes`, or std::nullopt when it cannot be read: no such file, no
// access, no file server in reach. Opening a file on a server out of reach can hang for
// half a minute, so the read gets `timeoutMs`; a hung read finishes in the background.
std::optional<QByteArray> read(const QString &path, qint64 maxBytes, int timeoutMs = 3000);

} // namespace RemoteFile
