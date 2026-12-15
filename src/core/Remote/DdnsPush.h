#pragma once

#include <QString>

namespace core {

/**
 * @file DdnsPush.h
 * @brief Whether to send a DDNS update now, and why.
 *
 * ### The bug this exists to fix
 *
 * `DdnsUpdater::updateNow()` cached the address it was about to send *before* sending
 * it, and neither failure branch put it back. So the sequence was:
 *
 *   1. the address changes, the updater notices and records the new one
 *   2. the update fails — wrong credentials, a hostname the DDNS Key does not cover,
 *      a network blip, anything
 *   3. every tick from then on compares the new address against the one it recorded in
 *      step 1, finds them equal, logs "IP unchanged — skipping update" and returns
 *
 * The timer went on firing every five minutes for ever, the log looked busy and
 * healthy, and the hostname stayed pointed at an address the household had not had for
 * eleven days. Nothing in the log said anything was wrong, because as far as the
 * updater was concerned nothing was: it had already pushed this address.
 *
 * Two things follow from that, and both are why this is a function rather than an
 * `if` in the middle of a network callback:
 *
 *   - "the address has not changed" is not sufficient grounds to skip. A failed
 *     attempt and a hostname that resolves elsewhere are both reasons to push the
 *     *same* address again.
 *   - the reason has to be reportable. "Skipping" and "retrying after a failure" are
 *     different events and the log has to be able to tell them apart, or the next
 *     person reads five minutes of identical lines and concludes the updater is fine.
 *
 * Pure, so every row below is one assertion instead of a machine with a broken No-IP
 * account.
 */
enum class DdnsPushReason
{
    /** The address is confirmed at No-IP and the hostname resolves here. */
    NotNeeded,

    /** Nothing has been confirmed yet, so there is nothing to compare against. */
    FirstRun,

    /** The visible address differs from the one No-IP last confirmed. */
    AddressChanged,

    /**
     * The last attempt did not succeed, so the address was never confirmed.
     *
     * Checked before AddressChanged on purpose: after a failure the two addresses are
     * usually equal, and treating that as "nothing to do" is the whole defect.
     */
    PreviousAttemptFailed,

    /**
     * No-IP accepted an update and the name still resolves somewhere else.
     *
     * Worth pushing again rather than only reporting, because the cheapest
     * explanations — a request that reached the wrong hostname, or one applied to a
     * DDNS Key covering no hostnames — are both fixed by a correctly addressed retry,
     * and the expensive one is only worth raising with the owner after retrying has
     * failed to shift it.
     */
    HostnameElsewhere,
};

/** Stable, untranslated name. For logs and for tests, which must not read the UI. */
QString ddnsPushReasonName(DdnsPushReason reason);

struct DdnsPushDecision
{
    bool           send   = false;
    DdnsPushReason reason = DdnsPushReason::NotNeeded;

    /** Ready to log, and never empty — including when the answer is "do nothing". */
    QString explanation;
};

/**
 * @brief Decides whether to push @p currentIp.
 *
 * @param currentIp The address just read from the public-address service. Empty means
 *        the service did not answer, which is never a reason to send anything.
 * @param lastConfirmedIp The address No-IP last *confirmed*, which is not the same as
 *        the last one sent. Empty on a first run.
 * @param previousAttemptFailed Whether the last attempt ended in updateFailed().
 * @param hostnameResolvesElsewhere Whether the last DNS cross-check disagreed.
 */
DdnsPushDecision planDdnsPush(const QString& currentIp,
                              const QString& lastConfirmedIp,
                              bool           previousAttemptFailed,
                              bool           hostnameResolvesElsewhere);

} // namespace core
