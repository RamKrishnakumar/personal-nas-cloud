#pragma once

#include <QObject>
#include <QString>

#include <memory>

class QTcpSocket;
class QTimer;

namespace core {

/**
 * @class ListenerProbe
 * @brief Opens one TCP connection to the server and closes it again.
 *
 * ### What this proves, and what it carefully does not
 *
 * Pointed at the machine's own overlay address rather than at loopback, a successful
 * connection establishes three things that are otherwise guesswork: something is
 * listening, it is listening on that interface and not only on 127.0.0.1, and the
 * port in the URL is the port in use. Those are the mistakes that produce a link
 * which fails from every other device while the window says the server is running.
 *
 * It does **not** prove that a peer can reach the server. A connection from this
 * machine to its own address is handled locally, so it passes whether or not an
 * inbound firewall rule would drop the same connection arriving from outside — and on
 * macOS, where the application firewall prompts once and then silently denies for
 * ever if the prompt was dismissed, that is exactly the failure left standing. The
 * only test that settles reachability is opening the link on the other device, and
 * the UI says so next to this one's result rather than letting a green tick imply
 * more than it is worth.
 *
 * Non-destructive by construction: it connects, notices, and disconnects without
 * sending a byte, so it appears in the server's log as nothing more than a connection
 * that asked for nothing.
 */
class ListenerProbe : public QObject
{
    Q_OBJECT

public:
    /** Long enough for a loaded machine, short enough not to look stuck. */
    static constexpr int DefaultTimeoutMs = 4'000;

    explicit ListenerProbe(QObject* parent = nullptr);
    ~ListenerProbe() override;

    /**
     * @brief Starts a probe, cancelling any already in flight.
     *
     * @param host An address or a name. Passing the MagicDNS name additionally tests
     *        that the name resolves, which is the other half of the common failure.
     */
    void start(const QString& host, quint16 port, int timeoutMs = DefaultTimeoutMs);

    /** True between start() and finished(). */
    bool isRunning() const;

signals:
    /**
     * @brief The result. Emitted exactly once per start().
     *
     * @param reached True when the connection was established.
     * @param detail The socket's own reason on failure, or the address reached on
     *        success. Never empty.
     */
    void finished(bool reached, QString detail);

private:
    void report(bool reached, const QString& detail);

    std::unique_ptr<QTcpSocket> m_socket;
    std::unique_ptr<QTimer>     m_timeout;
    QString                     m_target;

    /**
     * @brief Guards the single finished() per start().
     *
     * Needed rather than inferring it from the socket: both the socket's error and
     * the timeout can fire, whichever is second must say nothing, and the
     * no-address-to-test case reports before a socket exists at all.
     */
    bool m_running = false;
};

} // namespace core
