#include "core/Net/ListenerProbe.h"

#include <QDebug>
#include <QTcpSocket>
#include <QTimer>

namespace core {

ListenerProbe::ListenerProbe(QObject* parent)
    : QObject(parent)
    , m_timeout(std::make_unique<QTimer>())
{
    m_timeout->setSingleShot(true);
    connect(m_timeout.get(), &QTimer::timeout, this, [this] {
        // A timeout and a refusal mean different things and have to read
        // differently. Refused is something answering and saying no — usually the
        // wrong port. Timed out is nothing answering at all, which from outside is
        // what a firewall looks like.
        report(false, tr("timed out after %1 ms with no answer")
                          .arg(m_timeout->interval()));
    });
}

ListenerProbe::~ListenerProbe() = default;

bool ListenerProbe::isRunning() const
{
    return m_running;
}

void ListenerProbe::start(const QString& host, quint16 port, int timeoutMs)
{
    // Replaced rather than queued. The button that starts this can be pressed twice,
    // and a second socket would emit a second finished() for a result nobody is
    // looking at any more.
    if (auto* socket = m_socket.release()) {
        socket->disconnect(this);
        socket->deleteLater();
    }
    m_timeout->stop();

    m_running = true;
    m_target  = QStringLiteral("%1:%2").arg(host, QString::number(port));

    if (host.isEmpty()) {
        report(false, tr("there is no address to test yet"));
        return;
    }

    m_socket = std::make_unique<QTcpSocket>();

    connect(m_socket.get(), &QTcpSocket::connected, this, [this] {
        report(true, tr("connected to %1").arg(m_target));
    });

    connect(m_socket.get(), &QTcpSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) {
        report(false, m_socket ? m_socket->errorString()
                               : tr("the connection failed"));
    });

    m_timeout->start(timeoutMs > 0 ? timeoutMs : DefaultTimeoutMs);
    m_socket->connectToHost(host, port);
}

void ListenerProbe::report(bool reached, const QString& detail)
{
    if (!m_running)
        return;

    m_running = false;
    m_timeout->stop();

    // Detached from its signals before being destroyed, so closing it cannot
    // re-enter this function with a "remote host closed" error of our own making.
    //
    // Destroyed by the event loop rather than here, because this function is reached
    // *from* the socket's own connected and errorOccurred signals. Deleting a socket
    // inside one of its own handlers tears down the socket notifier that the event
    // dispatcher is in the middle of activating, and the access violation surfaces in
    // QObject::doActivate() with nothing of ours on the stack. See the matching note
    // in Upnp.cpp: that is the same defect, and it cost a day to find there.
    if (auto* socket = m_socket.release()) {
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }

    qInfo().noquote() << "[Probe]" << (reached ? "✅" : "⚠️") << m_target << "—"
                      << detail;

    emit finished(reached, detail);
}

} // namespace core
