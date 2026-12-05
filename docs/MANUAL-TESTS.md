# Manual acceptance tests

Run these before cutting a release, and after any change to the main window or the
Settings dialog.

The automated suites cover every rule behind the interface and none of the interface
itself — see *What the suites deliberately do not cover* in the README for why. This
is the rest, written so that somebody who did not make the change can run it.

Each test says what to do, what should happen, and **what it is actually for**: the
last part matters most, because a checklist whose reasons have been forgotten gets
shortened by whoever is in a hurry.

---

## 1. The window stays inside the screen

The defect: the control bar concatenated both addresses into one `QLabel`, and a
label asks the layout for as much width as its text needs. A MagicDNS name was enough
to push the window wider than a laptop screen, taking its own buttons off the
right-hand edge with it.

1. Start NestDrive on a display no wider than **1366 px**, at **125% scaling**.
2. Press **Start Server**.
3. Wait for the remote address to appear — the second address row.

Expected:

- [ ] The window does not grow when the address appears.
- [ ] Nothing is cut off at the right-hand edge.
- [ ] Both address rows show their full caption, a field, and a **Copy** button.

Then:

4. Drag the window's right edge as far left as it will go.

Expected:

- [ ] It narrows to roughly **560 px** and no further.
- [ ] The toolbar buttons that no longer fit move behind a **»** overflow arrow rather
      than disappearing or blocking the resize.
- [ ] The address fields scroll their text rather than widening. Clicking in one and
      pressing **End** reaches the port number.

Why it is written this way: addresses are in read-only `QLineEdit`s, whose size hint
is a fixed number of characters regardless of content. That is the property a label
does not have and the reason this test should keep passing.

---

## 2. A fresh install needs no file edited

The defect: on an installed Windows build `config.ini` lived under Program Files,
could not be written, and was therefore never created — so the defaults were the only
settings that install would ever have.

Run this as a **standard, non-administrator user**, on a machine that did not build
the package. That is the environment none of the automated checks exercise, and three
of the four defects found by the first real installs were only visible in it.

1. Install the package. Do not copy any `config.ini` anywhere.
2. Start NestDrive. Open **Settings → Advanced**.

Expected:

- [ ] **Settings file** names a path under the user's own profile
      (`%APPDATA%\NestDrive`, `~/Library/Application Support/NestDrive`, or
      `~/.local/share/NestDrive`), and that file exists on disk.
- [ ] **Written to** shows the managed certificate pair resolving into the same
      directory, not into the installation directory.

3. Change the port to `9191`. Save. Quit NestDrive **from its tray icon**, not just
   the window. Start it again.

Expected:

- [ ] The port is still `9191`.
- [ ] No "Settings not saved" warning appeared at any point.

---

## 3. Settings migrate, and nothing is lost

1. Quit NestDrive. Delete the per-user `config.ini` from the directory in test 2.
2. Put a `config.ini` beside the executable with a recognisable value — a storage
   folder that is not the default will do.
3. Start NestDrive.

Expected:

- [ ] The storage folder is the one from the file you placed.
- [ ] A `config.ini` now exists in the per-user directory with that value in it.
- [ ] **The file you placed is still there.** Nothing is deleted; it is the only copy
      of anything the import failed to carry over.

4. Quit. Edit the file beside the executable to a different value. Start NestDrive.

Expected:

- [ ] The value is **unchanged** — the per-user file wins outright, and the log says
      which file it ignored. Merging the two would leave no answer to "which value is
      in force".

---

## 4. Nothing is applied until Save, and never half of it

1. Open **Settings**. Change the port, the storage folder, and clear the hostname
   while leaving a DDNS username and password.
2. Press **Save**.

Expected:

- [ ] It does not close. An error appears **beside the hostname field**, not in a
      dialog.
- [ ] A second error appears beside the username and password, explaining that all
      three go together or none do.

3. Press **Cancel**.

Expected:

- [ ] The port and the storage folder are unchanged. Not one of the three edits was
      applied.

The reason for the third check: a half-applied configuration is the one outcome that
cannot be recovered from by pressing Cancel.

---

## 5. The managed certificate cannot be aimed at your own

1. Open **Settings → Advanced**.
2. Set **Managed certificate file** to exactly what **Settings → Public link** has in
   its **Certificate** field.
3. Save.

Expected:

- [ ] Refused, with an explanation beside the field.

What this is protecting: NestDrive rewrites the file named there on every renewal. The
renewal that destroyed your own certificate would run from a timer, weeks later, with
nobody watching.

---

## 6. Changing the port while serving

1. Start the server. Open **Settings**, change the port, Save.

Expected:

- [ ] A dialog asks whether to restart, and says that transfers in progress will stop.
- [ ] **No** leaves the server on the old port, and the status tooltip says the change
      applies at the next start.
- [ ] **Yes** restarts, and both address rows show the new port.

- [ ] Changing only the **storage folder** does *not* ask: the router holds it by
      reference and picks the change up on the next request.

---

## 7. Remote access reports which thing is wrong

This is the one worth the most time, because every state below used to look identical
in the window — a missing address and nothing else. The full table is in
[REMOTE-ACCESS.md §4a](REMOTE-ACCESS.md).

Take these in order; each is one thing changed from a working setup.

| Do this | **Settings → Remote access** should say |
|---|---|
| Rename the `tailscale` binary | Tailscale is not installed |
| Stop the Tailscale service | Tailscale is not responding |
| `tailscale down` | Tailscale is switched off |
| `tailscale logout` | Tailscale is not signed in |
| Turn MagicDNS off in the admin panel | MagicDNS is turned off for this tailnet |
| Stop the server | The server is not running |
| Delete the managed certificate pair | Serving without a certificate yet |
| Take every other device offline | Ready, but no other device is online |
| All correct, a phone signed in | Ready |

Expected in every case:

- [ ] A headline, an explanation, and a **next step** that names the thing to change.
- [ ] **Re-check** updates the answer without restarting NestDrive. This is the point
      of the button: the state being tested has just been changed by hand.
- [ ] Anything in Tailscale's own `Health` output appears verbatim, whatever the
      headline says — including when the headline is *Ready*.

Then:

- [ ] **Test the connection** on a working setup reports success **and** says in the
      same breath that this does not prove another device can reach the server. A
      green tick that implied otherwise would be worse than no test: the firewall case
      it cannot see is the main thing people use it to rule out.

---

## 8. Upgrading over a running copy (Windows)

The defect: `Error opening file for writing: C:\Program Files\NestDrive\MyNAS.exe`.

1. Install the current release. Start it. **Close the window** but do not quit — check
   the icon is still in the notification area.
2. Run the new installer.

Expected:

- [ ] It notices, and says NestDrive is running and has to close.
- [ ] **Cancel** stops the installation cleanly.
- [ ] **OK** closes NestDrive and the installation finishes with no file-writing
      error.
- [ ] The installed application starts afterwards and its settings survived.
