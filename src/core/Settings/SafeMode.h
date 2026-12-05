#pragma once

#include "core/Remote/RemoteMethod.h"

#include <QString>

namespace core {

/**
 * @brief Whether to start cautiously after repeated crashes, and what to say.
 */
struct SafeModeDecision
{
    bool active = false;

    /// For the log, whichever way the decision went.
    QString reason;

    /// For the window. Empty when inactive.
    QString notice;
};

/**
 * @brief Decides whether this launch should avoid the configured remote method.
 *
 * ### What this is, and what it is not
 *
 * Not a fix for anything. The crash this was prompted by is fixed at its cause — a
 * UDP socket destroyed inside its own readyRead handler, in UpnpClient::discover() —
 * and the remote method was never implicated in it. The correlation that made it
 * look otherwise was coincidence: what had changed on that network was a router
 * beginning to answer SSDP.
 *
 * It is a net for the next one. Remote access is where this application touches the
 * most things it does not control — a daemon, a router, a registrar, a mail server —
 * so it is where an unforeseen crash is most likely, and a crash during startup is
 * the one kind the owner cannot get past to change a setting.
 *
 * ### Why it does not change the saved setting
 *
 * The obvious implementation is to reset the stored method on a crash, and it is
 * wrong. A crash from an unrelated cause would then silently stop a public link
 * being published, with no indication that anything had been changed and no way to
 * tell that from the link simply breaking. That trades a visible crash for an
 * invisible misconfiguration, which is the worse of the two: a crash gets reported.
 *
 * So this decides only what *this run* does. The configured method stays in
 * config.ini untouched, is named in the notice so the owner knows what was set
 * aside, and comes back of its own accord on the next clean start.
 *
 * ### Why two, not one
 *
 * One unclean exit is not evidence of a loop. A power cut, a forced shutdown, a
 * killed process and an installer replacing the executable all look identical to a
 * crash from here, and none of them should change how the application starts. Two in
 * a row is the point at which "it crashes every time I open it" becomes the more
 * likely explanation.
 *
 * @param consecutiveUncleanStarts Launches in a row that found no record of the
 *        previous run exiting in an orderly way.
 * @param configuredMethod What the owner chose, which is left alone either way.
 */
SafeModeDecision planSafeMode(int consecutiveUncleanStarts,
                              RemoteMethod configuredMethod);

/// Launches in a row before the configured method is set aside for one run.
constexpr int SafeModeThreshold = 2;

} // namespace core
