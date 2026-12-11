#include "core/RemoteFile.h"

#include <QFile>
#include <QSemaphore>
#include <QThread>

// A QThread of its own: std::future (also behind QThread::create) and std::shared_ptr
// clash with the libstdc++ DLL in the MinGW build.
namespace {
class Reader : public QThread {
public:
    Reader(const QString &path, qint64 maxBytes) : m_path(path), m_maxBytes(maxBytes) {}
    QSemaphore done;
    std::optional<QByteArray> data; // only read after `done`

private:
    void run() override
    {
        QFile file(m_path);
        if (file.open(QIODevice::ReadOnly))
            data = file.read(m_maxBytes);
        done.release();
    }
    const QString m_path;
    const qint64 m_maxBytes;
};
} // namespace

namespace RemoteFile {

std::optional<QByteArray> read(const QString &path, qint64 maxBytes, int timeoutMs)
{
    auto *reader = new Reader(path, maxBytes);
    QObject::connect(reader, &QThread::finished, reader, &QObject::deleteLater);
    reader->start();
    if (reader->done.tryAcquire(1, timeoutMs))
        return reader->data; // still there: its deleteLater() waits for the event loop
    return std::nullopt;
}

} // namespace RemoteFile
