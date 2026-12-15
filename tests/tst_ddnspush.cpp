#include "core/Remote/DdnsPush.h"

#include <QtTest>

/**
 * @file
 * @brief Coverage for whether a DDNS update is worth sending.
 *
 * Written after the defect it describes was found in the field, on a hostname that had
 * been eleven days stale while the log reported it every five minutes as unchanged.
 *
 * The old code was one equality test inside a network callback:
 *
 *     if (wanIp == m_lastWanIp) { skip; }
 *     m_lastWanIp = wanIp;              // before the request was even sent
 *
 * Which is correct exactly as long as nothing fails. The address was recorded as
 * published at the moment it was *attempted*, so a refusal — a wrong password, a
 * hostname the DDNS Key did not cover, a dropped connection — left the updater
 * convinced the work was done. Every later tick agreed with it.
 *
 * So the first two tests below are the ones that matter. Both describe a state where
 * the current and the last-known address are identical and sending again is
 * nonetheless the only correct action, and neither could be expressed at all while
 * this logic lived where no test could link it.
 */
class TestDdnsPush : public QObject
{
    Q_OBJECT

private slots:
    void retriesAfterAFailureEvenWhenTheAddressIsUnchanged();
    void sendsAgainWhenTheHostnameResolvesElsewhere();
    void sendsOnAFirstRun();
    void sendsWhenTheAddressMoved();
    void staysQuietWhenEverythingIsConfirmed();
    void sendsNothingWithoutAnAddress();
    void aFailureOutranksEveryOtherReason();
    void everyOutcomeExplainsItself();
    void toleratesSurroundingWhitespace();
};

void TestDdnsPush::retriesAfterAFailureEvenWhenTheAddressIsUnchanged()
{
    // The exact field state: the address has not moved, and the last attempt to
    // publish it did not succeed. The old equality test skipped here, for ever.
    const core::DdnsPushDecision decision =
        core::planDdnsPush(QStringLiteral("117.192.33.76"),
                           QStringLiteral("117.192.33.76"),
                           /*previousAttemptFailed=*/true,
                           /*hostnameResolvesElsewhere=*/false);

    QVERIFY(decision.send);
    QCOMPARE(decision.reason, core::DdnsPushReason::PreviousAttemptFailed);
}

void TestDdnsPush::sendsAgainWhenTheHostnameResolvesElsewhere()
{
    // No-IP said yes and the name still points somewhere else. Retried rather than
    // only reported, because the two cheapest explanations — a request naming the
    // wrong hostname, or a DDNS Key covering none — are both fixed by a correctly
    // addressed retry, and the expensive one is only worth raising after that fails.
    const core::DdnsPushDecision decision =
        core::planDdnsPush(QStringLiteral("117.192.33.76"),
                           QStringLiteral("117.192.33.76"),
                           /*previousAttemptFailed=*/false,
                           /*hostnameResolvesElsewhere=*/true);

    QVERIFY(decision.send);
    QCOMPARE(decision.reason, core::DdnsPushReason::HostnameElsewhere);
}

void TestDdnsPush::sendsOnAFirstRun()
{
    const core::DdnsPushDecision decision =
        core::planDdnsPush(QStringLiteral("117.192.33.76"), QString(), false, false);

    QVERIFY(decision.send);
    QCOMPARE(decision.reason, core::DdnsPushReason::FirstRun);
}

void TestDdnsPush::sendsWhenTheAddressMoved()
{
    const core::DdnsPushDecision decision =
        core::planDdnsPush(QStringLiteral("117.192.33.76"),
                           QStringLiteral("117.247.30.50"), false, false);

    QVERIFY(decision.send);
    QCOMPARE(decision.reason, core::DdnsPushReason::AddressChanged);

    // Both addresses named, because "the address changed" without saying from what is
    // the one thing this line is asked for after the fact.
    QVERIFY2(decision.explanation.contains(QStringLiteral("117.192.33.76")),
             qPrintable(decision.explanation));
    QVERIFY2(decision.explanation.contains(QStringLiteral("117.247.30.50")),
             qPrintable(decision.explanation));
}

void TestDdnsPush::staysQuietWhenEverythingIsConfirmed()
{
    // The one path that sends nothing on purpose. Worth keeping: No-IP rate-limits a
    // client that repeats an unchanged address, and being blocked for abuse is a
    // worse outcome than a slightly stale record.
    const core::DdnsPushDecision decision =
        core::planDdnsPush(QStringLiteral("117.192.33.76"),
                           QStringLiteral("117.192.33.76"), false, false);

    QVERIFY(!decision.send);
    QCOMPARE(decision.reason, core::DdnsPushReason::NotNeeded);
}

void TestDdnsPush::sendsNothingWithoutAnAddress()
{
    // ipify did not answer. Distinct from an address that is not changing, because
    // the two look identical in a log and want different responses.
    const core::DdnsPushDecision decision =
        core::planDdnsPush(QString(), QStringLiteral("117.192.33.76"), true, true);

    QVERIFY(!decision.send);
    QVERIFY2(!decision.explanation.trimmed().isEmpty(), "must still say why");
}

void TestDdnsPush::aFailureOutranksEveryOtherReason()
{
    // Ordering is load-bearing, so it is asserted rather than left to reading the
    // function. A failure has to be reported as a failure even when the address also
    // moved, because "retrying after a refusal" and "publishing a new address" send
    // the reader of the log to different places.
    const core::DdnsPushDecision decision =
        core::planDdnsPush(QStringLiteral("117.192.33.76"),
                           QStringLiteral("117.247.30.50"),
                           /*previousAttemptFailed=*/true,
                           /*hostnameResolvesElsewhere=*/true);

    QVERIFY(decision.send);
    QCOMPARE(decision.reason, core::DdnsPushReason::PreviousAttemptFailed);
}

void TestDdnsPush::everyOutcomeExplainsItself()
{
    // The explanation is logged on every tick, including the quiet one, so that "why
    // has the hostname not moved" is answerable from the log rather than by reading
    // this file. That was the gap: the old quiet path said "IP unchanged — skipping",
    // which was true, unhelpful, and printed at a level an installed build dropped.
    for (const QString& current : { QString(), QStringLiteral("117.192.33.76") }) {
        for (const QString& confirmed : { QString(), QStringLiteral("117.247.30.50"),
                                          QStringLiteral("117.192.33.76") }) {
            for (const bool failed : { false, true }) {
                for (const bool elsewhere : { false, true }) {
                    const core::DdnsPushDecision decision =
                        core::planDdnsPush(current, confirmed, failed, elsewhere);

                    QVERIFY2(!decision.explanation.trimmed().isEmpty(),
                             qPrintable(QStringLiteral("%1 / %2 / %3 / %4")
                                            .arg(current, confirmed)
                                            .arg(failed)
                                            .arg(elsewhere)));

                    QVERIFY(!core::ddnsPushReasonName(decision.reason).isEmpty());
                }
            }
        }
    }
}

void TestDdnsPush::toleratesSurroundingWhitespace()
{
    // ipify returns a bare body and the trim happens at the caller, but a trailing
    // newline reaching here must not read as a different address and trigger an
    // update every five minutes for ever.
    const core::DdnsPushDecision decision =
        core::planDdnsPush(QStringLiteral(" 117.192.33.76\n"),
                           QStringLiteral("117.192.33.76"), false, false);

    QVERIFY(!decision.send);
}

QTEST_MAIN(TestDdnsPush)
#include "tst_ddnspush.moc"
