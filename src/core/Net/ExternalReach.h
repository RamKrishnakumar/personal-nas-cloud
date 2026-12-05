#pragma once

#include <QObject>
#include <QString>

#include <memory>

class QNetworkAccessManager;

namespace core {

/**
 * @brief What a connection attempt from the internet found.
 *
 * ### Why this exists
 *
 * Every other check in this application looks outwards from inside the network, and
 * on the question that matters most — *can anyone out there actually reach me* — that
 * vantage point is useless. A listening socket, a correct address, a hostname that
 * resolves and a forwarding rule that looks right can all be true at once while the
 * link is dead, and nothing visible from here distinguishes that from working.
 *
 * It is not a hypothetical. A forwarding rule for the right port, pointing at the
 * right machine, enabled, on a connection with a genuine public address, did nothing
 * for a day — because an older rule claimed the same external port and the router
 * matched that one instead. Address comparison said everything was fine. One
 * connection attempt from outside answered it immediately.
 *
 * ### Refused and timed out are different answers
 *
 * This is the distinction worth the whole feature, and it is lost if the result is
 * reduced to a boolean.
 *
 * **Refused** means a device at that address received the attempt and answered with a
 * reset. Packets arrive; the provider is not filtering; something is listening at the
 * edge and declining. That is a forwarding rule that is absent, disabled, or shadowed
 * by another — and it rules out carrier NAT, because a real device answered.
 *
 * **Timed out** means nothing answered at all. The packets died somewhere with no
 * reply, which is what a provider's filter and a drop-by-default firewall both look
 * like.
 *
 * Same symptom in a browser. Opposite causes, and opposite things to go and change.
 */
enum class ReachVerdict
{
    Unchecked,

    /// Something on the internet connected and the server answered.
    Open,

    /// A device at that address sent a reset. Reached the edge; nothing forwarded.
    Refused,

    /// Nothing answered. Filtered or dropped before anything could.
    Filtered,

    /// There is no public address or hostname to test yet.
    NoAddress,

    /**
     * The checking service itself could not be used.
     *
     * Kept separate because it is the one verdict that says nothing whatever about
     * the owner's network, and conflating it with Filtered — the tempting mistake,
     * since both are "no answer" — would send somebody to reconfigure a router over
     * somebody else's outage.
     */
    ServiceFailed,
};

/** Stable, untranslated. For logs and tests, which must not read the UI. */
QString reachVerdictName(ReachVerdict verdict);

/**
 * @brief A verdict, and what to do about it.
 */
struct ReachResult
{
    ReachVerdict verdict = ReachVerdict::Unchecked;

    QString headline;   ///< One line, fit for a label.
    QString detail;     ///< What was established, and what it rules out.
    QString nextStep;   ///< Empty when there is nothing to do.
};

/**
 * @brief Turns what the checking service reported into a verdict.
 *
 * Pure, and the reason this file has tests: the mapping is the whole diagnosis, and
 * it has to be right for text that arrives in a shape chosen by somebody else.
 *
 * @param serviceStatus HTTP status the checking service answered with, or 0 when the
 *        request to it did not complete at all.
 * @param serviceError Transport error reaching the service, or empty.
 * @param body What the service said. Error wording lives here for most such
 *        services, which report a failed fetch as a successful response describing
 *        the failure — so a 200 does not mean the target was reached.
 * @param target The address tested, for quoting back.
 */
ReachResult interpretExternalReach(int            serviceStatus,
                                   const QString& serviceError,
                                   const QString& body,
                                   const QString& target);

/**
 * @class ExternalReachCheck
 * @brief Asks something on the internet to connect back to this server.
 *
 * ### The endpoint is injected, not compiled in
 *
 * Doing this at all needs a host on the internet willing to make a request on the
 * owner's behalf, and this project has no server of its own to ask. So the service
 * is a setting with a default rather than a constant, which has three consequences
 * worth having: the owner can substitute one they trust, a service that disappears
 * does not need a new release, and the tests point it at a local stand-in and run
 * with no network at all.
 *
 * ### What it discloses
 *
 * The hostname or address being tested is sent to whichever service is configured,
 * because that is the thing being asked about. Nothing else is: no credentials, and
 * no part of the library. Worth stating plainly in the interface next to the button,
 * since it is the only feature here that tells a third party anything.
 */
class ExternalReachCheck : public QObject
{
    Q_OBJECT

public:
    /**
     * @brief Default service, and the `%1` it expects.
     *
     * `%1` is replaced with the percent-encoded URL to fetch. A service that takes
     * its target differently needs a different template, which is why this is a
     * format string rather than a base URL.
     */
    static const char* const DefaultServiceTemplate;

    /// Long enough for a connect timeout at the far end to happen and be reported.
    static constexpr int TimeoutMs = 45'000;

    explicit ExternalReachCheck(QObject* parent = nullptr);
    ~ExternalReachCheck() override;

    /** Overrides the service. Empty restores the default. */
    void setServiceTemplate(const QString& urlTemplate);
    QString serviceTemplate() const;

    bool isRunning() const { return m_running; }

    /**
     * @brief Tests `http://<host>:<port>/`.
     *
     * Always answers through finished(), including for an empty host, so a caller
     * never has to check first.
     */
    void start(const QString& host, quint16 port);

signals:
    void finished(const ReachResult& result);

private:
    void conclude(const ReachResult& result);

    std::unique_ptr<QNetworkAccessManager> m_net;
    QString m_serviceTemplate;
    QString m_target;
    bool    m_running = false;
};

} // namespace core

// Carried through a signal, so QSignalSpy and anything else storing it in a QVariant
// needs it registered. Declared rather than relying on moc's automatic registration,
// which covers the connection but not the QVariant round trip the tests make.
Q_DECLARE_METATYPE(core::ReachResult)
