#pragma once

#include <QString>

class QHostAddress;

namespace core {

/**
 * @brief Working out which of this machine's addresses other devices can reach.
 *
 * ### Why this is its own file
 *
 * It used to be eight lines inside FileServer::localIP(), which is compiled only
 * into the application executable — so no test could reach it, and it was wrong for
 * two releases on any machine with WSL, Hyper-V, Docker or VirtualBox installed.
 *
 * The failure was quiet and expensive. Those tools create a virtual switch holding a
 * *private* address, so a test for "is this RFC 1918" accepts it: 172.16.0.0/12
 * covers the 172.30.128.1 that `vEthernet (WSL (Hyper-V firewall))` holds, and
 * QNetworkInterface::allInterfaces() enumerated it ahead of the real Wi-Fi adapter.
 * The window then advertised an address that exists only inside this machine.
 * Someone on the same network following it got a connection timeout — which looks
 * exactly like the server being down, and the address itself is the last thing
 * anybody suspects.
 *
 * The same reasoning that moved the TLS loader and the certificate choice out of the
 * executable applies: a decision worth getting right is a decision worth testing.
 */

/**
 * @brief Whether @p address is one another device on this network could reach.
 *
 * Pure. Rejects IPv6, loopback and link-local, and also the overlay range
 * 100.64.0.0/10 — that one is a real, reachable address, but it belongs to
 * FileServer::overlayIP(), and returning it here would have the window offer a
 * tailnet address as the local-network one.
 *
 * Deliberately does **not** test for RFC 1918 membership. That test was the bug: it
 * is the property every virtual switch also has.
 */
bool isUsableLanAddress(const QHostAddress& address);

/**
 * @brief Whether an interface name looks like virtualisation rather than hardware.
 *
 * A heuristic, and flagged as one. Qt reports Hyper-V's switch as an ordinary
 * Ethernet interface and offers nothing to distinguish them, so matching on the name
 * is all that is available — which is why it is only ever used as a tie-breaker in
 * preferredLanAddress()'s fallback, never as the primary answer.
 */
bool looksLikeVirtualInterface(const QString& humanReadableName);

/**
 * @brief The address another device on this network should be pointed at.
 *
 * Asks the operating system rather than guessing: connecting a UDP socket sends no
 * packet, and makes the kernel report which local address it would use to reach that
 * destination. That is by definition the address on the interface holding the
 * default route — the one a browser elsewhere on the network can get to. No
 * heuristic about adapter names can compete with that, because the kernel is the
 * thing that decides.
 *
 * Falls back to the interface list when there is no route to the internet at all,
 * which is a real configuration for a NAS: the LAN works and the uplink is down.
 *
 * @return Empty when nothing usable was found, so the caller decides what to show.
 */
QString preferredLanAddress();

/**
 * @brief The address of the router this machine actually routes through.
 *
 * ### Why this is needed
 *
 * UPnP discovery is a multicast question, and *any* device on the network may answer
 * it. On a network with two routers — a second one behind the first, which is an
 * ordinary mesh or range-extender arrangement — the wrong one answers whenever the
 * first has UPnP switched off, which is a common default.
 *
 * It then reports its own WAN address, that address is compared against what the
 * internet sees, they differ, and the connection is classified from an answer given
 * by a device that is not in the path at all. On the network this was found on, the
 * result was a working public link reported as impossible and the DDNS updater
 * switched off.
 *
 * Checking the responder against this address is what tells a gateway from a
 * bystander. The two cases are otherwise identical on the wire: the same device
 * gives the same answer whether it is upstream of this machine or beside it, and
 * only the address it answered *from* distinguishes them.
 *
 * ### Why it is allowed to fail
 *
 * There is no portable API for this; Qt offers none. The implementation is per
 * platform, and on a platform with no implementation it returns empty — which callers
 * must read as "do not filter" rather than "no gateway". Degrading to today's
 * behaviour is right: a filter that silently rejected every answer would turn a
 * wrong diagnosis into no diagnosis at all.
 *
 * @return The gateway's address, or empty when it could not be determined.
 */
QString defaultGatewayAddress();

/**
 * @brief Whether a UPnP answer from @p responder should be believed.
 *
 * Pure, and separated from the lookup above so the rule can be tested without a
 * routing table. The rule is the whole point: trust the answer when the responder is
 * the gateway, and trust it anyway when the gateway is unknown, because refusing
 * everything would be worse than today.
 */
bool isGatewayAnswerTrustworthy(const QString& responder, const QString& gateway);

/**
 * @brief Reads the gateway out of Linux's `/proc/net/route`.
 *
 * Exposed for testing, and only meaningful on Linux. The format is a tab-separated
 * table whose addresses are little-endian hex, so `0100A8C0` is 192.168.0.1 — the
 * byte order is the part worth having a test for, since getting it backwards yields
 * a plausible-looking address that is simply wrong.
 *
 * @return The gateway for the default route, or empty when there is none.
 */
QString gatewayFromProcNetRoute(const QByteArray& table);

} // namespace core
