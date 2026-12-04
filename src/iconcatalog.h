#pragma once

#include <QObject>
#include <QProcess>
#include <QQueue>
#include <QStringList>
#include <QUrl>

class Driver;

// The service's built-in icon names, each with a preview picture rendered by
// `streamdock render-key` and kept on disk, so the inspector's icon grid pays
// for a render once per icon, not once per run.
//
// The catalog takes a Driver of its own for the renders: the Driver's replies
// carry no request id, so sharing one with another caller would mix them up.
class IconCatalog : public QObject {
    Q_OBJECT
    Q_PROPERTY(QStringList names READ names NOTIFY changed)

public:
    // An empty cacheDir means <cache location>/icons (~/.cache/berth/icons).
    explicit IconCatalog(Driver *driver, QString cacheDir = {}, QObject *parent = nullptr);

    QStringList names() const { return m_names; }
    // The cached preview as a file URL; empty until it has been rendered.
    Q_INVOKABLE QUrl previewUrl(const QString &name) const;
    // Lists the icons, then renders the previews not yet cached, a few at a
    // time. A call while a load is running does nothing.
    Q_INVOKABLE void load();

signals:
    void changed();
    void previewReady(const QString &name);
    void failed(const QString &message);

private:
    QString previewPath(const QString &name) const;
    void listed(const QByteArray &out);
    void pump();
    void fail(const QString &message);

    Driver *m_driver;
    QString m_cacheDir;
    QStringList m_names;
    QQueue<QString> m_queue;
    int m_inFlight = 0;
    bool m_loading = false;
};
