#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

struct HistoryEntry {
    enum Status { Answered = 0, Missed = 1, Failed = 2, Declined = 3 };

    qint64 id = 0;
    QString accountId;
    bool incoming = false;
    Status status = Answered;
    QString number;
    QString name;
    QDateTime startedAt;
    int duration = 0; // seconds
};

struct Contact {
    qint64 id = 0;
    QString name;
    QString number;
    bool blf = false;   // watch the busy lamp of this number
    QString blfAccount; // account to subscribe through; empty = the selected account
    bool shared = false; // from the administrator's phone book: read-only, negative id
};

// SQLite store for call history and the phone book (~/.local/share/kk-sip/kk-sip.db).
// The shared phone book (core/PhoneBook.h) is kept in memory next to the user's own
// contacts, never in the database, so a changed file replaces it cleanly.
class Database : public QObject {
    Q_OBJECT
public:
    explicit Database(QObject *parent = nullptr);

    bool open(QString *error);

    void addHistory(const HistoryEntry &e);
    QList<HistoryEntry> history(int limit = 500) const;
    void removeHistory(qint64 id);
    void removeHistory(const QList<qint64> &ids);
    void clearHistory();

    // The user's own contacts and the shared ones, by name. A shared contact whose number
    // the user has a contact for is left out: the user's own wins.
    QList<Contact> contacts() const;
    QList<Contact> ownContacts() const;
    void setSharedContacts(const QList<Contact> &shared);
    qint64 saveContact(const Contact &c); // insert when id == 0; shared contacts are read-only
    void removeContact(qint64 id);
    QString nameForNumber(const QString &number) const;

signals:
    void historyChanged();
    void contactsChanged();

private:
    QList<Contact> m_shared;
};
