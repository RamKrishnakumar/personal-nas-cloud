#include "core/Settings/SafeMode.h"

#include <QObject>

namespace core {

SafeModeDecision planSafeMode(int consecutiveUncleanStarts,
                              RemoteMethod configuredMethod)
{
    SafeModeDecision decision;

    if (consecutiveUncleanStarts < SafeModeThreshold) {
        decision.reason =
            consecutiveUncleanStarts <= 0
                ? QStringLiteral("The last run exited cleanly.")
                : QStringLiteral("One unclean exit, which is not yet a pattern.");
        return decision;
    }

    // Nothing to set aside. Automatic already works out the method from the
    // connection, and local-network-only touches nothing outside this machine — so
    // engaging here would announce a change that is not a change, and a notice that
    // does not correspond to anything is worse than no notice.
    if (configuredMethod == RemoteMethod::Auto
        || configuredMethod == RemoteMethod::LanOnly) {
        decision.reason = QStringLiteral(
            "Repeated unclean exits, but the configured method is already the "
            "cautious one, so there is nothing to set aside.");
        return decision;
    }

    decision.active = true;
    decision.reason = QStringLiteral(
        "Two or more unclean exits in a row: starting with remote access on "
        "Automatic for this run. The configured method is unchanged in config.ini.");

    // Names the method that was set aside, says the setting is intact, and says how
    // to get it back. All three matter: without the first the owner cannot tell what
    // changed, without the second they will re-enter a setting that was never lost,
    // and without the third they will not know it returns on its own.
    decision.notice = QObject::tr(
        "NestDrive did not close properly the last couple of times, so remote "
        "access is set to Automatic for this session. Your choice of %1 is still "
        "saved and will be used again after one normal shutdown — or select it "
        "again now to use it straight away.")
        .arg(describeRemoteMethod(configuredMethod));

    return decision;
}

} // namespace core
