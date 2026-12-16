# Reaching NestDrive from outside the house

## Summary

There are two ways out, they suit different internet connections, and **NestDrive
measures which one applies rather than asking you to know.**

| | Who can view | Needs a port forwarded | Works behind provider NAT |
|---|---|---|---|
| **Tailscale** | devices signed into your tailnet | no | **yes** |
| **Public link** | anyone with the link | yes | no |

The choice lives in the control bar and in **Settings → Remote access** (*Auto /
Tailscale / Public link / This network only*), stored as `[Remote] method`. Auto
prefers the public link where it works, because that is the one that needs nothing
installed on the viewing device.

It is one or the other, never both at once: the two need certificates for different
names, and Qt exposes no server-side SNI hook, so one listener can present exactly one
certificate.

This matters here because **the two connections in this household are one of each
kind** — the Airtel line is behind the provider's NAT and the BSNL line is not.

---

## 1. The measurement that decided this

Taken from the router's admin panel and from whatismyip.com, on the same connection,
at the same moment:

```
Connection type   PPPoE
Router WAN IP     172.40.42.138     ← what the router believes it has
Subnet mask       255.255.255.255
Public IP         111.91.226.113    ← what the internet actually sees
```

**The two differ.** That is the whole finding. There is a NAT between the router and
the internet, operated by the provider, which nobody on this end administers.

What that means concretely:

- A forwarding rule on the router maps `172.40.42.138:9090` to the laptop, and that
  part works correctly.
- But nothing on the internet can address `172.40.42.138`. It is not a routable
  destination.
- A connection to `111.91.226.113:9090` arrives at the provider's NAT, which holds no
  mapping for that port, and is dropped.

No router setting changes this. The port-forwarding page is working exactly as
designed; there is simply a second NAT behind it that the router cannot reach past.

`111.91.226.113` is also shared with other subscribers and changes on reconnect, so
pointing a DDNS hostname at it does not help either.

### Checking this on another connection

The usual advice is to look for an address in `100.64.0.0/10`, the range RFC 6598
reserves for this. That test gives a false negative here — this provider uses
`172.40.x`, which is neither RFC 1918 private space nor the reserved range.

**The reliable test is to compare the router's WAN IP against whatismyip.com.** If
they differ, port forwarding cannot work.

NestDrive now runs that comparison itself. It asks the router for its own WAN address
over **UPnP** and an external service for the address the internet sees, then compares
them — the direct question, rather than a guess from address ranges. The result is in
the **Remote access** dialog, along with the evidence.

Three outcomes:

- **Public IP** — the two agree. Forwarding a port will work.
- **Behind the provider's NAT** — they differ, or the public address is in the
  reserved range. Forwarding a port cannot work.
- **Not determined** — the router would not answer, which usually means UPnP is
  switched off in its settings, and the public address did not settle it alone. Make
  the comparison by hand once and record it as `[Remote] connectionType` in
  `config.ini`; NestDrive will use that whenever detection is inconclusive.

Detection runs at **every** startup and is trusted ahead of the stored value, because
the answer belongs to the connection and not to the machine. A laptop that moves
between these two providers would otherwise be told something true about the other
network.

### One consequence: DDNS stops publishing behind provider NAT

When the verdict is carrier-grade NAT, the DDNS updater is deliberately **not**
started. This is a refusal, not an optimisation: the address an external service
reports there belongs to the provider and is shared with other subscribers, so
publishing it would point this household's hostname at somebody else's connection.

### What this means for `DdnsUpdater`

The v0.4 DDNS updater is not broken. It does what it was built to do, and it is
useless on this connection through no fault of its own: there is no public address
for it to publish. It stays in the codebase and stays documented, because it is the
right answer the moment a public IP is available.

---

## 2. Why not libp2p

This was evaluated seriously and rejected on architecture, not maturity.

**The client is a browser, and we do not control it.** NestDrive serves media through
the browser's own HTTP stack: `<img src="/_thumb/…">`, `<video src="/_video/…">`, and
byte-range requests so a phone can seek inside a 4 GB file. A `<video>` element cannot
be pointed at a libp2p stream. Making it work would need js-libp2p running in the page
plus a Service Worker intercepting every fetch and proxying it over a WebRTC
datachannel — and a Service Worker requires a secure context, so HTTPS has to exist
first. The dependency runs in a circle.

There would also still be a hosted component to serve the page itself, and relay
infrastructure to run for NAT traversal.

libp2p is the right tool when both ends are your own application. Here one end is
Safari on somebody's phone.

### Would a native app change this?

Partly, and it is worth being precise about which part.

A native client on Windows, macOS, iOS and Android **does** remove the browser
constraint — that was the entire basis for rejecting libp2p above. Native clients can
speak QUIC, WebRTC, libp2p, WireGuard, anything.

What a native app does **not** remove is the need for a third party, because that need
comes from the address space rather than from the choice of client. Behind
carrier-grade NAT nobody outside can *initiate* a connection inwards. The only way two
hosts that both cannot be addressed ever meet is for both to dial **out** to some
mutually reachable third point, which then either introduces them — so they punch a
hole through both NATs and talk directly — or relays their traffic. That is how libp2p
works (circuit relay and AutoNAT), how WebRTC works (STUN and TURN), how Tailscale
works (DERP), and how Syncthing works. There is no arrangement of software that gets
two un-addressable hosts talking with no third party involved.

The good news is that the third party is tiny. Once the introduction is made, hole
punching succeeds through most carrier-grade NAT, and the media flows **directly**
between phone and laptop. The rendezvous carries a few kilobytes of signalling per
session.

Which is the actual argument for the decision below:

> **Tailscale is the networking half of that native app, already written.** It is a
> WireGuard data plane plus exactly that rendezvous, with hole punching, device
> identity and key rotation, shipping on all four target platforms.

Building the equivalent means ICE/STUN/TURN or libp2p in C++, a signalling server to
operate, a device pairing and identity system, then four client user interfaces, two
app-store review processes and a video player per platform. For one person that is
years of work, and it would *replace* a web interface that already exists and is
tested.

A native app still earns its place later, for the things a browser genuinely cannot
do: background photo upload from a phone, offline pinned files, hardware-decoded
playback, push notifications. Those are product features, not transport fixes, and
when they arrive they will talk to this same HTTP server over this same link.

---

## 3. The decision

**Tailscale, with port forwarding plus DDNS retained for anyone with a public IP.**

| | Who can view | Inbound port | Third party sees your files | Code changes |
|---|---|---|---|---|
| **Tailscale** | devices signed into your tailnet | none | no | none |
| Raw WireGuard | devices with a config file | yes, or a rented host | no | none |
| Port forward + DDNS | anyone with the link | yes | no | none |
| Cloudflare Tunnel | anyone with the link | none | **yes, in plaintext** | none |
| libp2p | nobody, without a Service Worker shim | none | no | very large |

Notes on the ones not chosen:

- **Raw WireGuard** does not actually solve this on its own. It still needs one
  endpoint with a reachable port, so it means either a forwarded port — back to the
  start — or renting a host to act as the hub. Tailscale is WireGuard plus the missing
  rendezvous.
- **Cloudflare Tunnel** does work through carrier-grade NAT, needs no client install,
  and gives a real certificate. It is rejected because it terminates TLS at
  Cloudflare's edge, so a third party reads your family's photos in the clear, which
  contradicts the point of self-hosting. Their terms also restrict serving large
  volumes of non-HTML content, which is to say video.
- **Tailscale Funnel** exposes a tailnet service publicly with no client install, and
  is useful for handing out an occasional link. It is bandwidth-limited and explicitly
  not intended for video, so it is not the default.

The honest cost of the choice: **every device that views the library has to have
Tailscale installed and signed in.** There is no plain shareable link for somebody who
has not done that. If that matters, the answer is a public IP (below), not a different
overlay.

---

## 4. Setting it up

### On the machine running NestDrive

1. Install Tailscale and sign in: `tailscale up`.
2. Enable **MagicDNS** and **HTTPS Certificates** for your tailnet, once, at
   <https://login.tailscale.com/admin/dns>.
3. Start NestDrive and press **Start Server**.

That is the whole of it. There is nothing to edit, and in particular **do not set
`useHttps`** — see the note below. NestDrive finds Tailscale, reads this machine's
MagicDNS name, requests a certificate into its own pair of files, and switches the
running server from `http` to `https` as soon as it arrives, without a restart.

Step 2 is the one that cannot be done from here, and skipping either half produces a
failure that looks nothing like its cause:

- **Without HTTPS Certificates**, no certificate can be issued. NestDrive now reads
  `CertDomains` from `tailscale status` and says so outright, rather than finding out
  by requesting one and failing.
- **Without MagicDNS**, the name in the URL resolves on no device at all. The server
  listens perfectly, the certificate is valid, nothing appears in any log — because no
  request ever arrives — and the link fails everywhere except the machine serving it.
  **Settings → Remote access** reports this one specifically.

### What `useHttps` does, and why it is ignored here

`useHttps=true` means "serve HTTPS using *my own* certificate at `certPath`/`keyPath`",
and it is for the public-link method only. Up to v0.7 it was consulted on this path
too, and setting it was actively harmful twice over:

- Its default `cert.pem` is not shipped with a release — deliberately, since one
  shared private key is worse than none — so the server refused to start, naming a
  file the owner had never been told to create.
- Where the file did exist, it was a certificate for a public hostname, which cannot
  cover a `.ts.net` name. Presenting it over MagicDNS gives a name mismatch: the one
  certificate error browsers will not quietly let anyone past.

The only way out was to point `certPath` at NestDrive's own managed file by hand, in a
`config.ini` that on Windows lived somewhere unwritable. From v0.8 the managed
certificate wins on this path whatever `useHttps` says, and the decision is covered by
`tests/tst_tlsselection.cpp` so it cannot be reordered back.

Serving plain HTTP over the overlay, while waiting for a certificate or with
`useTailscaleCert=false`, is not the hole it appears to be: **Tailscale already
encrypts the traffic end to end**, so what plain HTTP costs here is the browser
padlock and the secure-context features that depend on it, not confidentiality.

The window then shows both addresses in their own rows, each with a Copy button, and
**Settings → Remote access** shows the stage the setup has reached.

### On each viewing device

Install Tailscale, sign into the same account, and open the URL from the **Remote
access** dialog — something like:

```
https://nestdrive.tail1a2b3c.ts.net:9090
```

**Use the name, not the `100.x.y.z` address.** The certificate is issued for the name,
so connecting by address produces exactly the browser warning that having a real
certificate is meant to remove.

Three things are commonly believed about this and all three are wrong, each costing
somebody an afternoon of changing settings that cannot help:

- **An exit node is not involved.** An exit node changes where that device's ordinary
  internet traffic goes. It has no bearing on reaching this machine.
- **No port has to be forwarded.** That is the other method entirely, in §5.
- **This is not a public link.** Somebody who is not signed into your tailnet cannot
  open it at all, which is the point.

---

## 4a. When it works here and not there

Every one of these used to show up in the window the same way — a missing address and
nothing else — and they need different things done about them. NestDrive now reports
which, in **Settings → Remote access**, as a stage with a next step. The list is
`core::RemoteStage` in `src/core/Remote/RemoteDiagnostics.h`, and the order is the
order they have to be fixed in.

| What it says | What is actually wrong | What to do |
|---|---|---|
| Tailscale is not installed | No binary beside NestDrive or on `PATH` | Install it; or set the path in **Settings → Tailscale** |
| Tailscale is not responding | The binary ran; the background service did not answer | Start Tailscale from the tray or menu bar |
| Tailscale is switched off | Signed in, connection turned off | `tailscale up`, or its own menu |
| Tailscale is not signed in | No tailnet, so no name and no certificate | Sign in with the account the viewing devices use |
| MagicDNS is turned off | The name resolves nowhere | Enable it at `login.tailscale.com/admin/dns` |
| The server is not running | Everything else is ready | **Start Server** |
| Serving without a certificate | Either waiting, or HTTPS certificates are not enabled | The dialog distinguishes the two and says which |
| The certificate is for a different name | Browsers will refuse it outright | **Re-check**, which requests one for this name |
| Ready, but no other device is online | Nothing here is wrong | Sign the viewing device in |

### What Tailscale itself is complaining about

`tailscale status` carries a `Health` array, and NestDrive now shows it verbatim
whatever the stage says. On a real Windows install it turned up this:

```
"Health": [
  "Tailscale failed to set the DNS configuration of your device: Access is denied.",
  "Access is denied."
]
```

**Be precise about what this does and does not break**, because it is easy to read it
as the explanation for everything and then spend an afternoon on the wrong thing.

The Tailscale service could not write DNS settings onto its own network adapter on
*this* machine. So:

- **This machine cannot resolve MagicDNS names.** `ping phone.tail1a2b3c.ts.net` from
  here fails, and so would opening another peer's web interface by name.
- **Other devices can still resolve this machine's name.** Their own Tailscale client
  does that resolution, from the tailnet's DNS, and is unaffected by a failure here.
- **Peer-to-peer connectivity is unaffected.** The node is online, has its overlay
  address, and `tailscale cert` works — which is why a certificate is issued
  regardless.

So it is a real fault worth fixing, and it is *not* on its own a reason another device
cannot open the link. On Windows, in order:

1. Restart the service as Administrator — `net stop Tailscale` then
   `net start Tailscale`, or Services → Tailscale → Restart.
2. Sign out and back in: `tailscale up --reset`.
3. Reinstall Tailscale, which rebuilds the virtual adapter.
4. As a workaround, `tailscale set --accept-dns=false` stops Tailscale managing DNS
   here at all. The warning goes away and so does name resolution *from* this
   machine; nothing changes for the devices connecting *to* it.

### Testing the listener

**Settings → Remote access → Test the connection** opens one TCP connection to the
MagicDNS name and port and closes it again, sending nothing. A success establishes
three things that are otherwise guesswork: something is listening, it is listening on
that interface rather than only on loopback, and the name resolves.

It does **not** prove a peer can reach the server, and the dialog says so next to the
result. A connection from this machine to its own address never leaves the local
network stack, so it passes whether or not the same connection would be dropped
arriving from outside — which is exactly the firewall case being ruled out. On macOS
in particular, the application firewall prompts once for an unsigned binary and then
denies silently for ever if that prompt was dismissed; check **System Settings →
Network → Firewall → Options**. The only test that settles reachability is opening the
link on the other device.

### Renewal

Certificates last 90 days. NestDrive checks once at startup and then daily, renews
inside 14 days of expiry, and installs the result into the running server without a
restart — a download in progress is not interrupted, and connections opened afterwards
get the new certificate.

Nothing renews while the application is closed, which is why the check also runs on
startup. A machine switched off for two months renews on its next launch, before
anyone connects.

Adjust the window with `certRenewDays` in `[Remote]`. Zero or negative values are
ignored rather than obeyed; taken literally they would mean "renew only once it has
already expired".

---

## 5. The public link, on a connection that has a public IP

This is the path that gives you something to send to a relative who has installed
nothing. It needs three things: a public address, a forwarded port, and a certificate
for your DDNS hostname.

### Step 1 — confirm the connection

Open **Remote access…**. It must say **Public IP address**. If it says anything else,
stop — the rest cannot work, and the dialog explains why.

If your provider does not give you a public address, one is commonly available in
India for roughly ₹200–600 per month. Worth one phone call; it is the only way to get
a link that needs nothing installed.

### Step 2 — forward the port

Press **Forward the port** in the Remote access dialog. NestDrive asks the router over
UPnP, and confirms first — this adds a rule to equipment you own, which is why it is
never automatic and why `upnpPortForward` defaults to off.

If the router refuses or has UPnP disabled, add the rule by hand following
[importantsteps.md](../src/core/DdnsUpdater/importantsteps.md).

Common UPnP refusals, reported verbatim because their wording is the useful part:

- **error 718: ConflictInMappingEntry** — a rule for that port already exists,
  possibly pointing somewhere else. Remove it in the router first.
- **error 606** — the router will not accept mappings from this machine. Usually a
  setting; sometimes the provider has locked it.

### Step 3 — get a certificate for the hostname

**This certificate is yours, not NestDrive's.** On this path NestDrive only reads
`certPath` / `keyPath` and warns when they are wrong or expiring — it will never
overwrite them. That is deliberate: the tool below installs its own renewal task,
which keeps working while NestDrive is closed, and nothing in this process can match
that.

On Windows, [win-acme](https://www.win-acme.com/) is a single executable:

```
wacs.exe --target manual --host nestdrive.ddns.net --store pemfiles --pemfilespath .
```

Point **Settings → Public link** at the files it writes — the file pickers there
check both exist before saving, and the dialog refuses to let these be the same files
as NestDrive's own managed pair, since those are rewritten on every renewal. Tick
**Serve HTTPS using my own certificate** on the same page. The loader accepts EC or
RSA keys and full chains, so whatever win-acme produces will work.

**HTTP-01 needs inbound port 80 forwarded too**, for the challenge. If your provider
blocks inbound 80 — plausible on a residential line — use **DNS-01** instead, which
needs a DNS provider with an API. No-IP's free tier is not usable for that; DuckDNS
is, and so is a cheap domain on Cloudflare.

### Step 4 — test it the only way that counts

From a phone on **mobile data with Wi-Fi off and Tailscale switched off entirely**,
open `https://nestdrive.ddns.net:9090`. Padlock, no warning. Nothing short of that
proves it.

---

## 6. What is still unverified

Honest status, because none of the automated tests touch a real network — they run
against a fake CLI, so they prove the plumbing and nothing about the transport.

- Whether hole punching beats this particular provider's NAT, or whether traffic falls
  back to a relay. `tailscale status` says which; a relayed connection is noticeably
  slower for video. **Unmeasured.**
- Real-world throughput for video over the overlay. **Unmeasured.**
- Which TLS backend Qt selects in a packaged build. The test suite reports OpenSSL
  3.6.2 under its own environment, but Qt chooses at runtime based on whether it can
  load OpenSSL, and `windeployqt` does not ship those DLLs — so a packaged build
  likely falls back to Schannel. `core::describeTlsBackend()` logs the answer at
  startup; read it rather than assuming.

  From v0.9 that line reaches a file rather than a console nobody is watching —
  `main()` records it on every launch and `core::Logger` writes it to
  `<data>/logs/nestdrive.log`. This had been costly: a macOS build was investigated
  twice from the outside for a handshake that failed *after* the certificate loaded,
  the socket bound and the firewall allowed the connection. `supportsSsl()` being
  false answers that in one line, and the answer was being printed, to nowhere, on
  every server start. Read the log before forming a hypothesis about TLS.
- The Schannel path specifically has never served a real request. Up to this work the
  only certificate it had ever been given was a single self-signed RSA file.
- **UPnP has never spoken to a real router.** The parsers are tested exhaustively
  against captured document shapes, but discovery, the SOAP calls and
  `AddPortMapping` have only ever run against fixtures. Expect the first real
  attempt to turn something up.
- Whether BSNL allows inbound port 80, which decides whether win-acme can use the
  HTTP-01 challenge or needs DNS-01. **Unmeasured.**

## 7. One bug worth remembering

The first version of the Tailscale path shipped with a defect that a real iPhone
found in about thirty seconds, and the shape of it is worth recording.

`CertRenewer` asked only *"is the certificate close to expiry?"*. The self-signed
certificate from `scripts/gen-cert.sh` is valid for years, so the answer was "nothing
to do" — and the real certificate was never requested at all. The server went on
presenting a certificate for `nestdrive.local` while being reached at a `.ts.net`
name, and Safari refused it, correctly.

Two things made it survive testing. The check conflated *"has it expired"* with *"is
it the right certificate"*, which are different questions. And the no-op path logged
nothing, so there was no trace of the decision anywhere — the only symptom was a
warning on a phone.

The renewer now tests the name as well as the date, via
`CertRenewer::covers()`, matching against subject alternative names only because
that is what browsers do. And **every** renewal decision is logged, including the ones
where nothing happens.

---

## 5a. When No-IP says it worked and the link still does not

Diagnosed on a real account, and worth writing down because every signal NestDrive
had said the setup was correct.

The symptom was a public link that never connected. The log said:

```
[DDNS] No-IP response: "nochg 117.247.31.59"
[DDNS] ✅ Updated. IP: "117.247.31.59"
```

`nochg` is a success in the DynDNS v2 protocol. It establishes three things: the
credentials were accepted, the account owns the hostname, and the address stored
against it is the one just sent. What it does **not** establish is what the hostname
resolves to — and that turned out to be a different thing entirely:

```
$ nslookup nestdrive.ddns.net 1.1.1.1
Address: 34.199.8.144          ← an AWS host belonging to No-IP

$ curl -i http://nestdrive.ddns.net/
HTTP/1.1 302 Found
location: https://116.73.44.156    ← a stale address, typed in months earlier
```

The hostname was configured as a **Web Redirect** rather than a **DNS Host (A)**
record. In that mode No-IP keeps the address the update API sends — which is why the
update succeeds for ever — while the public A record points at their own servers,
which HTTP-redirect port 80 to a target entered by hand on their website.

Nothing can be reached that way:

- A browser resolving the name gets No-IP's server, not your machine.
- On the server's port there is nothing listening there, so the link times out.
- On port 80 it is redirected to an address typed in by hand, losing the port.
- No certificate authority will issue for the name, because an HTTP-01 challenge
  validates against No-IP's server rather than yours.

**The fix is on no-ip.com:** open the hostname and change its type to
**DNS Host (A)**. A redirect and a DNS host are different products that look alike in
the dashboard.

### What NestDrive does about it now

`DdnsUpdater` resolves the hostname after every accepted update and compares the
answer against the address No-IP confirmed. A mismatch is reported in the window, in
the Remote access dialog and in the log, and names the record type rather than only
the symptom — see `DdnsUpdater::hostnameMismatch`.

That check is one DNS lookup. Not having it is what made this take an evening:
the updater reported success every five minutes, and the one question nobody was
asking was what the name actually pointed at.

### Two more things this turned up

**The connection override is now in the Settings dialog.** When the router will not
answer UPnP, `classifyConnection()` returns Unknown and `resolveRemoteMethod()`
refuses the public link rather than hand out a guess that times out. The owner can
settle it — the WAN address on the router's admin page against whatismyip.com — and
recording that answer used to mean hand-editing `config.ini`, which on an installed
Windows build is a file under Program Files that cannot be written. **Settings →
Public link → This connection.**

**The Tailscale certificate is no longer served on the public method.** It is issued
for a `.ts.net` name and cannot cover a DDNS hostname, so presenting it put a name
mismatch in front of every visitor — worse than plain HTTP, because it teaches
whoever was sent the link to click through the warning that distinguishes a real
interception from an expected one. The public method now serves plain HTTP until a
certificate covering the hostname exists, and the window says plainly that the
password is exposed until then. See `tests/tst_tlsselection.cpp`.

### DDNS Keys: two hostnames, not one

No-IP offers two ways to authenticate an update client, and the second changes the
shape of the configuration in a way that is easy to miss.

An **account login** uses your No-IP email and password, and the hostname you update
is the hostname you share. One name, one job.

A **DDNS Key** is a credential pair generated per group of hostnames, separate from
your account login, and the recommended choice. With a key, No-IP's
[documented client setup](https://www.noip.com/support/knowledgebase/how-to-setup-and-use-a-ddns-key)
is:

| Field | Value |
|---|---|
| Username | the DDNS Key's username |
| Password | the DDNS Key's password |
| Hostname | `all.ddnskey.com` |

`all.ddnskey.com` is a **keyword, not an address**. It means "every hostname this key
covers". Nobody can open it — the domain is No-IP's — and the address you actually
share stays the record you created, such as `nestdrive.ddns.net`.

So the two are different values, and NestDrive has two fields:

```ini
[DDNS]
username=<ddns key username>
password=<ddns key password>
hostname=nestdrive.ddns.net      ; shared, served, certified
updateHostname=all.ddnskey.com   ; sent in the update request
```

In the application: **Settings → Public link → Hostname** and **Hostname to update**.
Leave the second empty for an account login.

Until v0.8 there was one field doing both jobs, so entering what No-IP's instructions
tell you to enter produced a working updater and a published link pointing at
`all.ddnskey.com` — updates succeeding every five minutes, a clean log, and a link
that could never work. `all.ddnskey.com` is now refused in the public hostname field
with a message naming the field it belongs in; see
`tests/tst_settingsdraft.cpp::rejectsTheDdnsKeyKeywordAsThePublicHostname`.

The DNS cross-check in §5a resolves the **public** hostname for the same reason —
resolving the keyword would report a mismatch on every correctly configured key.

### What a DDNS provider does and does not give you

Worth stating plainly, because assuming otherwise leads to a lot of wasted effort:

> **No-IP does not provide HTTPS for your server.** Plain dynamic DNS is *only* DNS —
> it keeps a name pointing at your changing address. Nothing proxies your traffic,
> nothing terminates TLS, and No-IP never sees a request.

So on the public method the certificate is entirely yours to obtain and install, for
the hostname you own — §5 step 3. A padlock appears because NestDrive presents a
certificate a browser accepts, not because of anything the DNS provider did.

Two things are easy to confuse with it:

- **Paid SSL certificates** sold in the No-IP dashboard. Those are a certificate you
  buy and then install here yourself; Let's Encrypt is free and does the same job.
- **No-IP Tunnels** (beta at the time of writing). That *is* a proxy: it terminates
  TLS on their infrastructure and forwards to an agent on your machine, so it needs
  no port forwarding and no certificate of yours. It is a different product with
  different trade-offs — their servers see your traffic — and NestDrive does not
  integrate with it. If port forwarding turns out to be impossible on your
  connection, it is worth knowing about.

### The provider is currently No-IP specifically

`DdnsUpdater` posts to `dynupdate.no-ip.com` and that endpoint is compiled in. The
protocol it speaks — DynDNS v2 — is used by several providers, so making the endpoint
configurable would be a small change; it has not been made because nothing has asked
for a second provider yet. Until it is, a hostname from another provider will not be
updated by these fields even when it resolves, and the Settings dialog says so.

### The address shown for "this network" was wrong

Found when a device on the same network could not reach a running server. NestDrive
was advertising `172.30.128.1`, which on that machine is
`vEthernet (WSL (Hyper-V firewall))` — an adapter that exists only inside the machine.
The real address was `192.168.1.100` on the Wi-Fi adapter.

The old test was "is this an RFC 1918 private address", which sounds exactly right
and is the property every virtual switch also has: `172.16.0.0/12` covers
`172.30.128.1`, and `QNetworkInterface::allInterfaces()` returned it first. Anyone
with WSL, Hyper-V, Docker or VirtualBox installed got an unreachable address, and the
symptom — a connection timeout — is indistinguishable from the server being down.

It now asks the operating system instead of guessing: connecting a UDP socket sends
no packet and makes the kernel report which local address it would use to reach the
internet, which is by definition the one on the interface holding the default route.
See `core::preferredLanAddress()` and `tests/tst_localaddress.cpp`. The address is
also logged on every start, because it is the first thing anyone needs when a device
on the same network cannot connect.
