#include "core/Remote/DdnsPush.h"

#include <QObject>

namespace core {

QString ddnsPushReasonName(DdnsPushReason reason)
{
    switch (reason) {
    case DdnsPushReason::NotNeeded:             return QStringLiteral("notNeeded");
    case DdnsPushReason::FirstRun:              return QStringLiteral("firstRun");
    case DdnsPushReason::AddressChanged:        return QStringLiteral("addressChanged");
    case DdnsPushReason::PreviousAttemptFailed: return QStringLiteral("previousAttemptFailed");
    case DdnsPushReason::HostnameElsewhere:     return QStringLiteral("hostnameElsewhere");
    }

    return QStringLiteral("notNeeded");
}

DdnsPushDecision planDdnsPush(const QString& currentIp,
                              const QString& lastConfirmedIp,
                              bool           previousAttemptFailed,
                              bool           hostnameResolvesElsewhere)
{
    DdnsPushDecision decision;

    const QString current   = currentIp.trimmed();
    const QString confirmed = lastConfirmedIp.trimmed();

    // Nothing to send. Reported rather than silent, because a public-address service
    // that has stopped answering looks exactly like an address that is not changing,
    // and the two want very different responses from whoever is reading the log.
    if (current.isEmpty()) {
        decision.explanation =
            QObject::tr("No address to publish: the public-address service did not "
                        "answer. Nothing sent.");
        return decision;
    }

    // ── Ordered deliberately ──────────────────────────────────────────────────
    // A failure comes first because after one the two addresses are normally equal,
    // and letting the equality test win is exactly the bug this function was written
    // to remove: one failure would otherwise suppress every retry for as long as the
    // address held steady, which on a home connection is days.
    if (previousAttemptFailed) {
        decision.send   = true;
        decision.reason = DdnsPushReason::PreviousAttemptFailed;
        decision.explanation =
            QObject::tr("Retrying %1: the last update did not succeed, so this address "
                        "has never been confirmed.")
                .arg(current);
        return decision;
    }

    // Likewise. The address is right by definition here — No-IP confirmed it — and
    // what is wrong is somewhere between the update and the DNS answer.
    if (hostnameResolvesElsewhere) {
        decision.send   = true;
        decision.reason = DdnsPushReason::HostnameElsewhere;
        decision.explanation =
            QObject::tr("Sending %1 again: the update was accepted but the hostname "
                        "still resolves somewhere else.")
                .arg(current);
        return decision;
    }

    if (confirmed.isEmpty()) {
        decision.send   = true;
        decision.reason = DdnsPushReason::FirstRun;
        decision.explanation =
            QObject::tr("Publishing %1: nothing has been confirmed yet.").arg(current);
        return decision;
    }

    if (current != confirmed) {
        decision.send   = true;
        decision.reason = DdnsPushReason::AddressChanged;
        decision.explanation =
            QObject::tr("Publishing %1: the address moved from %2.")
                .arg(current, confirmed);
        return decision;
    }

    // The only path that sends nothing on purpose. No-IP rate-limits a client that
    // repeats an unchanged address, so this branch is worth keeping — it was simply
    // being reached in three situations where it did not apply.
    decision.explanation =
        QObject::tr("Nothing to do: %1 is confirmed at No-IP and the hostname resolves "
                    "here.")
            .arg(current);

    return decision;
}

} // namespace core
