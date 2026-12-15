# NestDrive — User Guide

NestDrive turns a computer you already own into your own private cloud. Your photos,
videos and files stay on your own disk, and you reach them from a web browser on any
device.

This guide is also available inside the application: **Help → User Guide**.

---

## 1. Getting started

1. **Choose the folder to share.** Press *Choose Folder* and pick the folder holding
   the files you want to reach. Everything inside it becomes available; nothing
   outside it does.
2. **Press Start Server.**
3. **Open the link.** The window shows an address. Type it into a browser on your
   phone or another computer.
4. **Sign in.** The first launch asks you to create an account. Nobody can see your
   files without one.

If the window shows two addresses, the upper one works only on your home network and
the lower one works from anywhere. Each has a **Copy** button.

---

## 2. Reaching your files from outside the house

There are three ways, chosen in **Settings → Remote access**. They differ in what
you have to set up and in who can open the link.

| Method | Setup needed | Who can open it |
|---|---|---|
| **This network only** | None | Devices on your home Wi-Fi |
| **Tailscale** | Install an app on each device | Only your own devices |
| **Public link** | Router and hostname setup | Anyone with the link |

### Which should you pick?

**Start with Tailscale.** It is free for personal use, it needs no router changes, it
works even on connections where a public link is impossible, and it gives you a
proper HTTPS address with no certificate work. The cost is that every device you
want to view from needs the Tailscale app installed and signed in to the same
account.

**Choose a public link** if you want to open your library on a device you cannot
install anything on — a friend's laptop, a smart TV, a work computer. It is more
setup and it exposes a sign-in page to the internet.

---

## 3. Tailscale

1. Install Tailscale from [tailscale.com/download](https://tailscale.com/download) on
   the computer running NestDrive.
2. Sign in. A free personal account is enough.
3. Install Tailscale on each phone, tablet or laptop you want to view from, and sign
   in **to the same account**.
4. In NestDrive, set **Settings → Remote access → Method** to *Tailscale*.

NestDrive takes care of the rest, including the HTTPS certificate.

### Three things people expect that are not true

- **You do not need an exit node.** Leave that switched off.
- **You do not need to forward a port.** Tailscale does not use one.
- **The link does not work in a browser on a device that is not signed in.** This is
  the point of it, not a fault. If the page will not load, check that the viewing
  device has Tailscale running and is signed in to the same account.

---

## 4. Public link

A public link has three separate parts, and all three must work. They fail
independently, which is why the window reports them separately.

```
   your hostname  →  your home's address  →  your router  →  this computer
   (a DNS record)      (changes over time)   (port forward)   (NestDrive)
```

### 4.1 Does your connection support it at all?

Some internet providers put their customers behind a shared address. If yours does,
**no amount of setup can make a public link work** — there is nothing on the internet
that can address your router. NestDrive says so when it detects this.

To check by hand: open your router's admin page and find its **WAN address**, then
compare it with what [whatismyip.com](https://whatismyip.com) reports.

- **Same number** → a public link can work. Carry on to §4.2.
- **A private number** — one starting `192.168.`, `10.` or `172.16`–`172.31` →
  another router of **yours** is in front of this one. See §4.5; a public link is
  still possible, with more setup.
- **Different, and not private** → your provider operates a NAT in between, and no
  setting on any router can change it. Use Tailscale.

NestDrive makes this same comparison itself and reports the answer. Where your
router refuses to say — many have UPnP switched off, which is how NestDrive asks —
it says the result is unconfirmed rather than guessing, and you can settle it in
**Settings → Public link → This connection**.

### 4.5 If you have two routers

A second router plugged into the first — a range extender in router mode, or a mesh
unit, or an older router reused as a Wi-Fi point — creates a second, separate
network. Devices on the inner network get addresses like `192.168.0.x` while the
outer one hands out `192.168.1.x`.

A public link then has to cross **both** routers, so it needs a forwarding rule on
each: the outer router forwards to the inner router's address, and the inner router
forwards to this computer.

**The better answer is usually to remove the second network entirely.** Put the inner
router into **access-point** or **bridge** mode: switch off its DHCP server and run
the cable from the outer router into one of its **LAN** ports rather than its
internet/WAN port. Then there is one network, one address for this computer, one
forwarding rule, and moving between the two Wi-Fi points changes nothing.

Either way, your dynamic DNS hostname keeps working: the address the internet sees
is your household's regardless of which of your routers you are connected to, so
NestDrive carries on keeping the hostname pointed at it.

### 4.2 Forward a port on your router

Your router must be told to pass incoming connections to this computer.

1. Open your router's admin page — usually `http://192.168.1.1`.
2. Find **Port Forwarding**, sometimes called *Virtual Server*, *NAT* or *Port
   Mapping*.
3. Add a rule:
   - External port: `9090` (start and end both `9090`)
   - Internal address: **this computer's address on your network**, which NestDrive
     shows in the window
   - Internal port: `9090`
   - Protocol: `TCP`
4. Save, and reboot the router if it asks.

**Three mistakes that cost people hours:**

- **A second rule for the same external port.** Routers match the *first* rule and
  ignore the rest. If an old rule already mentions port 9090, delete it — otherwise
  your new one never runs, and the symptom is identical to having no rule at all.
- **A rule bound to the wrong WAN interface.** Fibre and DSL routers often have
  several connections listed (internet, VoIP, management). If the form offers a
  choice, pick the internet one. A rule on the wrong one sits in the table looking
  perfectly correct and does nothing.
- **Your computer's address changing.** It is usually handed out automatically and
  can change, at which point your rule points at nothing. Set a **static DHCP
  reservation** for this computer in the router so it always gets the same address.

### 4.3 Get a hostname that follows your address

Your home's address changes from time to time, so a link containing it stops working.
A dynamic DNS hostname solves this: the name stays the same and NestDrive keeps it
pointed at your current address.

**Setting one up with No-IP** (free):

1. Create an account at [noip.com](https://www.noip.com).
2. Choose **Dynamic DNS → No-IP Hostnames → Create Hostname**.
3. Enter a name — you get something like `yourname.myddns.me`.
4. Set the record type to **DNS Host (A)**. This matters: if you pick *Web Redirect*
   instead, the name will never point at your computer no matter what else you do.
5. Create a **DDNS Key** under *Dynamic DNS → DDNS Keys*. You get a username and a
   password. Write them down — the password is shown only once.
6. In NestDrive, open **Settings → Public link** and fill in:

   | Field | What to enter |
   |---|---|
   | Hostname | your own name, e.g. `yourname.myddns.me` |
   | Username | the DDNS Key's username |
   | Password | the DDNS Key's password |
   | Hostname to update | `all.ddnskey.com` |

   The last one looks odd and is correct. `all.ddnskey.com` is a keyword meaning
   "every hostname this key covers" — it is not an address anyone can open, which is
   why your own hostname goes in the first field.

**Other providers.** Dynu, FreeDNS, ClouDNS and DynDNS all speak the same update
protocol, so the same fields work. Keep your own hostname in the first field and
leave *Hostname to update* empty unless your provider tells you otherwise.

### 4.4 Testing it

**You usually cannot test a public link from your own home network.** Many routers do
not send a connection back to themselves, so the link fails from your own Wi-Fi while
working perfectly from outside.

Test from a phone with **Wi-Fi switched off**, using mobile data.

### 4.6 The two links, and which to use

On the public method the window shows two addresses from anywhere, not one:

| Row | Example | What it is for |
|---|---|---|
| **From anywhere** | `http://nestdrive.myddns.me:9090` | The one to keep and to share. The name follows your connection when the address changes. |
| **Direct address** | `http://117.192.33.76:9090` | Your address right now. Works immediately, and stops working the day your provider hands out a new one. |

Both reach the same server, and both need the port forwarded. Keep the name, but use
the direct address when the name does not work — that gap is usually the dynamic DNS
update being late, wrong, or not happening, and it can last days without anything
appearing to be broken.

The direct address is always `http://`, never `https://`. No certificate authority
will issue a certificate for a bare address, so an `https` link to one can only ever
produce a browser warning.

Both are emailed to you, and a new email goes out every time your public address
changes. See §6.

---

## 5. HTTPS, and why a public link starts as HTTP

`https://` means the connection is encrypted. Without it, the password you type into
the sign-in page travels across the internet readable.

- **Tailscale** gives you HTTPS automatically, with nothing to set up.
- **A public link** starts as plain HTTP.

A browser only trusts an encrypted connection if it can check a *certificate* issued
for the exact name you typed. That has two consequences:

- **An address cannot have one.** `https://203.0.113.5:9090` will always warn, because
  no certificate authority issues certificates for home addresses that change. Bare
  addresses are HTTP only.
- **A hostname can.** Certificates are free from Let's Encrypt, but obtaining one is
  a separate step, and your dynamic DNS provider does not do it for you — it only
  answers the name lookup and never touches your traffic.

Until a certificate is in place, treat a public link as temporary, and prefer
Tailscale for anything you care about.

---

## 6. Email notifications

NestDrive can email you the link whenever it changes — when your provider hands out a
new address, for instance. Set it up in **Settings → Notifications**.

On the public method the email carries **both** addresses from §4.6, each labelled
with what it is for, and a fresh one is sent **every time your public address
changes**. NestDrive checks that address every five minutes, so an email arrives
within a few minutes of the change whether or not your hostname is being updated —
including when you publish it with No-IP's own client instead of with NestDrive.

Nothing is sent while sharing is limited to your own network, because there would be
no link that works anywhere else. Nothing is sent when the address has not moved
either: an email per check would mean you stop reading them, and then miss the one
that matters.

### Why it asks for your own mail account

There is no free service NestDrive could send through on your behalf. A key built
into a published application gets found and used by other people within days. So
this sends through a mailbox you already have, and nothing is shared with anyone who
was not already handling your email.

### Setting it up with Gmail

1. Turn on two-step verification in your Google account.
2. Create an **app password** for NestDrive at
   [myaccount.google.com/apppasswords](https://myaccount.google.com/apppasswords).
   Your ordinary password will be refused.
3. Fill in **Settings → Notifications**:

   | Field | Value |
   |---|---|
   | Send to | your own address |
   | Mail server | `smtp.gmail.com` |
   | Port | `587` |
   | Encryption | STARTTLS |
   | Username | your Gmail address |
   | Password | the app password from step 2 |
   | Send as | leave empty |

4. Press **Send a test email**.

Other providers work the same way; the mail server name and port come from their help
pages. Outlook uses `smtp-mail.outlook.com` on port 587.

**One thing worth knowing:** the link is the way in to your files, so whoever can read
that mailbox can reach your library's sign-in page. They would still need an account
to get past it.

---

## 7. Where your settings live

Your settings and credentials are stored in a file called `config.ini`:

- **Windows:** `%APPDATA%\NestDrive\config.ini`
- **macOS:** `~/Library/Application Support/NestDrive/config.ini`
- **Linux:** `~/.local/share/NestDrive/config.ini`

**Settings → Advanced** shows the exact path. You never need to edit this file by
hand — everything in it can be changed in Settings — but it is the file to copy if
you want a backup. It contains your passwords, so keep it private.

### The log file

NestDrive keeps a log of what it did — when the server started, which address it
found, what No-IP replied, whether a certificate loaded. It lives in a `logs` folder
beside `config.ini`, and **Settings → Advanced** shows the exact path there too.

Two buttons beside it:

- **View recent log** shows the last 200 lines, with a button to copy them. This is
  the thing to send if you are reporting a problem.
- **Open log folder** opens it in Explorer or Finder.

The log is capped at three files of 2 MB, so it can never take more than 6 MB however
long NestDrive runs. Passwords are removed before anything is written, so the file is
safe to share — but read it before sending it to a stranger, as it does contain your
network's addresses and your hostname.

If you are reproducing a problem for a bug report, switch on **Record every request as
well (verbose)** first. Leave it off the rest of the time: with it off the log records
what the server did, and with it on it records every file anyone opened, which buries
the former in the latter.

---

## 8. If something is not working

Before working through these: **Settings → Advanced → View recent log**. Most of the
problems below name themselves in there, and the line that explains a failure is
usually within the last twenty.

### The link works at home but not from outside

Almost always the port forward. Work through §4.2, and check specifically for an old
duplicate rule using the same port.

### Nothing works, even at home

- Is the server started? The button says *Stop Server* when it is running.
- Are you using the address NestDrive shows, including the `:9090` on the end?
- Is the viewing device on the same Wi-Fi? Some homes have two networks — a second
  router, or a guest network — and devices on one cannot always reach the other.

### The browser warns the connection is not private

Expected on a public link without a certificate. See §5.

### A Tailscale link will not open

The viewing device needs Tailscale installed, running, and signed in to the same
account. See §3.

### "This connection is behind the provider's NAT"

Your provider does not give your home its own address, so a public link cannot work.
Use Tailscale. See §4.1.

### "Behind a second router"

A router of your own is in front of this one. A public link needs a forwarding rule
on both, or the inner router switched to access-point mode. See §4.5. Your hostname
keeps updating either way.

### I moved the computer between my two Wi-Fi points and the link changed

Expected: the two routers hand out addresses on different networks, so this computer
has a different address on each, and a forwarding rule naming one of them does not
apply on the other. §4.5 explains how to end up with a single network instead.

### No email arrives

Press **Send a test email** in *Settings → Notifications*. The message it shows
reports what the mail server said, which is usually the whole answer — most often an
ordinary password used where an app password is required. Check the spam folder too.

---

## 9. Keeping it safe

- **Use a strong password** on your NestDrive account. On a public link, the sign-in
  page is reachable by anyone.
- **Prefer Tailscale** for anything private. The connection is encrypted and only your
  own devices can reach it.
- **Share only the folder you mean to.** NestDrive serves the folder you choose and
  nothing above it.
- **Keep `config.ini` private.** It holds your passwords.
