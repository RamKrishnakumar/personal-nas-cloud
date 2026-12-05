#include "core/Settings/SafeMode.h"

#include <QtTest>

/**
 * @file
 * @brief Coverage for starting cautiously after repeated crashes.
 *
 * Worth being clear about what this guards, because it would be easy to read it as a
 * fix for something. The crash that prompted it is fixed at its cause — a UDP socket
 * destroyed inside its own readyRead handler — and the remote method was never
 * implicated. What made it look otherwise was coincidence.
 *
 * This is a net for the next one, and the tests below are mostly about the net being
 * the right shape. Two properties matter more than the threshold:
 *
 *   - the owner's saved setting is never touched, only set aside for one run
 *   - a single unclean exit changes nothing, because a power cut, a forced
 *     shutdown and an installer replacing the executable all look like a crash
 *     from here and none of them should change how the application starts
 */
class TestSafeMode : public QObject
{
    Q_OBJECT

private slots:
    void aCleanPreviousRunChangesNothing();
    void oneUncleanExitIsNotYetAPattern();
    void twoUncleanExitsSetTheMethodAside();
    void staysOffWhenThereIsNothingToSetAside();
    void theNoticeNamesWhatWasSetAsideAndSaysItIsKept();
    void everyOutcomeExplainsItself();
    void aNegativeCountIsTreatedAsClean();
};

void TestSafeMode::aCleanPreviousRunChangesNothing()
{
    const core::SafeModeDecision decision =
        core::planSafeMode(0, core::RemoteMethod::Public);

    QVERIFY(!decision.active);
    QVERIFY(decision.notice.isEmpty());
}

void TestSafeMode::oneUncleanExitIsNotYetAPattern()
{
    // The threshold is two, and this is the test that holds it there. A single
    // unclean exit has at least four innocent explanations — power cut, forced
    // shutdown, killed process, installer replacing the executable mid-upgrade —
    // and acting on any of them would change how the application starts for somebody
    // whose application is working perfectly.
    const core::SafeModeDecision decision =
        core::planSafeMode(1, core::RemoteMethod::Public);

    QVERIFY(!decision.active);
    QVERIFY(decision.notice.isEmpty());
}

void TestSafeMode::twoUncleanExitsSetTheMethodAside()
{
    // "It crashes every time I open it" is now the likelier explanation, and this is
    // the case the owner cannot get past on their own: a crash during startup leaves
    // no window in which to change the setting.
    for (const int starts : { 2, 3, 17 }) {
        const core::SafeModeDecision decision =
            core::planSafeMode(starts, core::RemoteMethod::Public);

        QVERIFY2(decision.active, qPrintable(QString::number(starts)));
        QVERIFY(!decision.notice.isEmpty());
    }

    // Tailscale too: the rule is about the method being something other than the
    // cautious default, not about which one it is.
    QVERIFY(core::planSafeMode(2, core::RemoteMethod::Tailscale).active);
}

void TestSafeMode::staysOffWhenThereIsNothingToSetAside()
{
    // Automatic is already what safe mode would switch to, and local-network-only
    // touches nothing outside this machine. Engaging for either would announce a
    // change that is not a change — and a notice describing something that did not
    // happen is worse than no notice, because it sends the owner looking for it.
    QVERIFY(!core::planSafeMode(5, core::RemoteMethod::Auto).active);
    QVERIFY(!core::planSafeMode(5, core::RemoteMethod::LanOnly).active);
}

void TestSafeMode::theNoticeNamesWhatWasSetAsideAndSaysItIsKept()
{
    // Three things the notice has to carry, and the reason for each:
    //
    //   - the method's name, or the owner cannot tell what changed
    //   - that the setting is still saved, or they will re-enter something that was
    //     never lost
    //   - that it returns by itself, or they will not know to simply restart
    //
    // The second is the one that makes this design different from resetting the
    // stored setting, so it is the one most worth pinning down.
    const core::SafeModeDecision decision =
        core::planSafeMode(2, core::RemoteMethod::Public);

    QVERIFY2(decision.notice.contains(
                 core::describeRemoteMethod(core::RemoteMethod::Public)),
             qPrintable(decision.notice));

    QVERIFY2(decision.notice.contains(QStringLiteral("still"), Qt::CaseInsensitive)
                 && decision.notice.contains(QStringLiteral("saved"),
                                             Qt::CaseInsensitive),
             qPrintable(decision.notice));

    QVERIFY2(decision.notice.contains(QStringLiteral("again"), Qt::CaseInsensitive),
             qPrintable(decision.notice));
}

void TestSafeMode::everyOutcomeExplainsItself()
{
    // The reason is logged on every launch, including the ordinary one, so that
    // "why did it start like this" is answerable from the log alone rather than by
    // reading this file.
    for (const int starts : { 0, 1, 2 }) {
        for (const auto method : { core::RemoteMethod::Auto,
                                   core::RemoteMethod::Public,
                                   core::RemoteMethod::Tailscale,
                                   core::RemoteMethod::LanOnly }) {
            const core::SafeModeDecision decision =
                core::planSafeMode(starts, method);

            QVERIFY2(!decision.reason.trimmed().isEmpty(),
                     qPrintable(QStringLiteral("%1 / %2")
                                    .arg(starts)
                                    .arg(core::describeRemoteMethod(method))));
        }
    }
}

void TestSafeMode::aNegativeCountIsTreatedAsClean()
{
    // A hand-edited config file, which is a file the owner is explicitly allowed to
    // look at. Nonsense in it must not switch anything on.
    QVERIFY(!core::planSafeMode(-3, core::RemoteMethod::Public).active);
}

QTEST_MAIN(TestSafeMode)
#include "tst_safemode.moc"
