#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantMap>

// What Ctrl+C or Ctrl+X took: a key, a round button or the knob, whole, and
// the pictures it shows, read when it was copied. It lives for the Berth
// session, apart from the set being edited, so opening another set keeps it.
class KeyClipboard : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasEntry READ hasEntry NOTIFY changed)
    Q_PROPERTY(QString kind READ kind NOTIFY changed)

public:
    explicit KeyClipboard(QObject *parent = nullptr) : QObject(parent) {}

    bool hasEntry() const { return !m_kind.isEmpty(); }
    // "key", "round" or "knob"; "" while empty.
    QString kind() const { return m_kind; }
    // The set entries by role, without their position or name: a key's under
    // "key"; a round button's under "control" and "strip"; the knob's under
    // "knob_press", "knob_ccw", "knob_cw" and "strip". An empty slot is {}.
    QVariantMap entry() const { return m_entry; }
    // The set folder it came from, that set's name, and the open folder page
    // ("" for the main page).
    QString sourceSet() const { return m_sourceSet; }
    QString sourceName() const { return m_sourceName; }
    QString sourceFolder() const { return m_sourceFolder; }
    // Set-relative picture path -> its bytes when copied.
    QHash<QString, QByteArray> pictures() const { return m_pictures; }

    void hold(const QString &kind, const QVariantMap &entry, const QString &sourceSet, const QString &sourceName,
              const QString &sourceFolder, const QHash<QString, QByteArray> &pictures);
    Q_INVOKABLE void clear();

signals:
    void changed();

private:
    QString m_kind, m_sourceSet, m_sourceName, m_sourceFolder;
    QVariantMap m_entry;
    QHash<QString, QByteArray> m_pictures;
};
