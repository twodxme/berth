#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

// What a set's file (set.yaml) looked like when Berth last read or wrote
// it: whether it was there, its size, modification time and SHA-256. A
// save compares it with the file as it is now, so a change made elsewhere
// (another editor, an agent, the command line) is asked about instead of
// being overwritten.
class SetFileStamp {
public:
    // The file at `path` as it is now; an empty path is a missing file.
    static SetFileStamp of(const QString &path);

    bool exists() const { return m_exists; }
    // "" when `now` holds what this stamp saw, "changed" when the file was
    // rewritten with other bytes (or appeared), "deleted" when it is gone.
    QString changeTo(const SetFileStamp &now) const;

private:
    bool m_exists = false;
    qint64 m_size = 0;
    QDateTime m_modified;
    QByteArray m_sha256;
};
