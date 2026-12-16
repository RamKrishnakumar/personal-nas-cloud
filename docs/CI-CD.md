# Continuous integration and releases

How NestDrive gets tested on every change and packaged for three platforms.

Two workflows, with one rule between them: **`ci.yml` tests, `release.yml` packages and
publishes, and `release.yml` only ever runs on `main`.**

It used to run only on `production`, which meant two merges to get a package anybody
could install, and a new version number every time you wanted to test one. It now has
three channels — artifacts on a pull request, a pre-release on a merge, a release when
you say so — described in [§4](#4-cutting-a-release).

---

## 1. What runs, and when

`.github/workflows/ci.yml`.

| Job | Where | Runs on | Blocking |
|---|---|---|---|
| **Secrets and hygiene** | Linux | **every push, every PR** | yes |
| **Linux · x86_64 · GCC** | `ubuntu-latest` | PRs, and pushes to `main` / `develop` / `production` | yes |
| **Windows · x64 · MSVC** | `windows-latest` | same | yes |
| **macOS · Apple Silicon · Clang** | `macos-latest` | same | yes |
| **Compiler warnings** | Linux | PRs only | **no** |

### Why the build is not on every push

Three operating systems is roughly eight minutes and three runners. During a day's
work most pushes are saves, and "does it still build" has not changed since the last
one — so paying the full matrix each time buys very little.

The matrix therefore runs where its answer is used: **on a pull request**, which is
what branch protection actually gates, and on a direct push to a long-lived branch,
because those bypass review and would otherwise never be built at all.

Pushing to a feature branch still runs `guard`, so a leaked private key is caught in
twenty seconds no matter where it was pushed. That is the one check whose value does
not survive being deferred.

**To force a full run before the work is ready, open the pull request as a draft** —
`pull_request` fires for drafts, so the matrix runs without asking anyone to review.

### Why these and not a linter

There is no `clang-format` or `clang-tidy` gate, on purpose.

**A C++ compiler is the only authority on whether C++ is valid**, so "does it build on
all three platforms" *is* the syntax check — and it is the one check that catches what
this project is most exposed to. A Windows-only API reached without a `Q_OS_WIN` guard
compiles cleanly on the author's machine and fails only on hardware the author does not
own. Three compilers on three operating systems find that in eight minutes.

`clang-format` was considered and rejected for now. This codebase has a deliberate,
hand-tuned layout — aligned trailing comments, prose-width explanatory blocks — and no
`.clang-format` reproduces it. Adding one would reformat thousands of lines in a diff
that buries real changes, to settle a question nobody is arguing about.

`clang-tidy` is a better eventual fit, but it starts noisy. The warnings job is the
honest first step: it reports what `-Wall -Wextra` finds without blocking anyone, so
the count can be driven down deliberately. **Promote it to blocking once it reads
zero** — that is the point at which it starts preventing regressions rather than
reporting history.

### Details worth knowing

- **`fail-fast: false`.** A Linux failure does not cancel macOS. Each platform's
  verdict is independent, and hiding one turns a single fix-and-push cycle into two.
- **`ctest -j 2`**, not the runner's core count. A dozen suites bind real TCP sockets
  on localhost; more parallelism makes them compete for ports. A flaky gate is worse
  than a slow one, because a failure nobody trusts gets re-run instead of read.
- **`--output-junit` as well as `--output-on-failure`.** At `-j 2` ctest interleaves
  two suites into one output stream, and diagnosing the first macOS failure cost two
  extra rounds because one suite's assertions were printed inside another's and the
  first suite's were lost entirely. The XML has one entry per test with its own
  message, and is uploaded with the failure logs. **Read that, not the console log,
  when a parallel run fails.**
- **`QT_QPA_PLATFORM=offscreen`.** Four suites link `Qt6::Gui`, so `QTEST_MAIN` gives
  them a `QGuiApplication`, which will not start without a platform plugin. Runners
  have no display.
- **`qtimageformats` is installed.** Without it thumbnails come out as JPEG, because
  `ThumbnailCache` prefers WebP when the plugin is there and falls back silently when
  it is not — so the suites would pass while testing the fallback on every platform.
- **The install tree is verified** on every platform, not just built. A broken install
  rule would otherwise surface first on `production`, which is the one branch where it
  must not.

---

## 2. What the release workflow produces

`.github/workflows/release.yml`. Only `main` triggers it; everything else is refused by
the `version` job, which is also the single place deciding which of the three channels a
run is.

| Trigger | Builds packages | Publishes | Can write to the repository |
|---|---|---|---|
| Pull request into `main` | yes | artifacts only | `pull-requests: write`, nothing more |
| Push to `main` (the merge) | yes | pre-release | `contents: write` |
| `workflow_dispatch` → Promote | **no**, reuses the rc's files | release | `contents: write` |

A pull request proves the thing packages on all three platforms *and* hands you
something installable, without ever holding permission to publish a release. That
permission boundary is deliberate: a workflow triggered by a pull request that can write
releases is the standard way this kind of pipeline becomes a way to ship arbitrary code,
and one author is not a reason to build the habit in.

See [§4](#4-cutting-a-release) for the procedure and the reasoning.

| Platform | Artifact | Built with |
|---|---|---|
| Windows 10/11 x64 | `NestDrive-<version>-windows-x64.exe` (NSIS installer) and `.zip` (portable) | `windeployqt` via `cmake --install`, then CPack |
| macOS Apple Silicon | `NestDrive-<version>-macos-arm64.dmg` | `macdeployqt`, ad-hoc `codesign`, `hdiutil` |
| Linux x86_64 | `NestDrive-<version>-linux-x86_64.AppImage` | `linuxdeploy` with its Qt plugin |

Plus a `SHA256SUMS.txt`, and release notes generated from the commits since the
previous tag.

### The production-only rule, enforced three times

"We only publish from production" is the kind of rule that holds until someone picks
the wrong branch from a dropdown. So:

1. `on.push.branches` lists only `production` — no other push can start the workflow.
2. The `version` job **fails** unless this is a push to `production`, a pull request
   whose *base* is `production`, or a dispatch on `production`. `workflow_dispatch`
   can be aimed at any branch, so trigger filtering alone is not enough. Note it has
   to read `github.base_ref` for the pull-request case: on a PR `github.ref` is
   `refs/pull/N/merge`, so comparing it would reject every PR.
3. Every other job `needs: version`, so that refusal stops the whole run.
4. The `publish` job additionally requires `event_name == 'push'`. This is what lets
   a pull request build and verify the packages while being structurally unable to
   release them.

Only the final `publish` job can write to the repository, and its permission is scoped
to `contents: write` — enough to create a release, nothing else.

### The version is calculated, not written down

Nobody edits a version number. `scripts/next-version.sh` takes the last `v*` tag as
the baseline and reads the Conventional Commits since it:

| Commit | Effect | Example |
|---|---|---|
| `feat:` | minor | 0.6.0 → 0.7.0 |
| `fix:` `perf:` | patch | 0.6.0 → 0.6.1 |
| `feat!:` or a `BREAKING CHANGE:` footer | major — **but see below** | 1.2.0 → 2.0.0 |
| `chore:` `docs:` `ci:` `refactor:` `test:` `style:` `build:` | none | |

**Below 1.0 a breaking change bumps the minor, not the major.** `0.x` means the
interface is not being promised yet, and letting one `feat!:` jump straight to 1.0.0
would announce a stability nobody decided on.

**Commits with nothing conventional to go on still produce a patch.** Not every commit
in this repository is written in conventional form — *"fix the path to the
application"* reads like a fix and parses as nothing — and a release that reused the
published version would overwrite the existing one instead of making a new one.

### Why there is nothing to merge back

The version lives in **tags**, and a tag belongs to a commit rather than to a branch.
Every branch containing the commit therefore already agrees about the version, with no
synchronising step at all.

Had the number stayed in `CMakeLists.txt` it would have to be edited, committed to
`production`, and then merged into `main` and `develop` to stop them disagreeing —
pushes to protected branches, from a workflow, racing whatever else is in flight. That
whole mechanism is not automated here; it is **deleted**.

`CMakeLists.txt` takes the version from, in order:

1. `-DNESTDRIVE_VERSION=X.Y.Z`, which the release workflow passes. The build has to be
   told, because the tag for the version being built does not exist yet — it is
   created only once publishing succeeds, which is what makes the number conditional
   on a successful deploy.
2. `git describe --tags`, so any ordinary clone — including one opened in Qt Creator —
   reports the release it descends from.
3. `NESTDRIVE_FALLBACK_VERSION`, for a source download with no `.git`. A floor, not a
   statement about what is released.

Releasing is therefore: **merge to `production`.** Nothing else.

---

## 3. One-time setup

> **Partly superseded.** Since releases are cut from `main` rather than by merging into
> `production`, the settings that actually need to be in place are the four in
> [§4b](#4b-repository-settings-this-needs). What follows is kept because the
> *reasoning* about merge methods and required checks still applies, and because §8 and
> §9 refer back to it — but `production` no longer receives pull requests, so its
> ruleset no longer needs the packaging jobs as required checks, and the merge-commit
> rule for it no longer applies. It is moved by the promote job instead.

Three things to do once, none of which a workflow file can do for itself.

### a. Create the production branch

```sh
git checkout main
git pull
git checkout -b production
git push -u origin production
```

### b. Merge method — squash into `main`, merge commit into `production`

The two merges in this repository need **different** methods, and getting either one
wrong costs a version bump silently. So the repository allows both, and a ruleset per
branch permits only the right one.

**Settings → General → Pull Requests:**

- Tick **Allow squash merging**, and set *Default commit message* to
  **"Pull request title"**.
- Tick **Allow merge commits**.
- Untick **Allow rebase merging**.

Then restrict them per branch, in the rulesets from §3d — under *Require a pull
request before merging* → **Allowed merge methods**:

| Ruleset | Allowed method | Why |
|---|---|---|
| `main`, `develop` | **Squash** only | the PR title becomes the one commit subject |
| `production` | **Merge commit** only | the release's own commits must stay in the history |

#### Why squash into `main`

`scripts/next-version.sh` reads commit subjects with `git log --no-merges`, so a merge
commit's own `Merge pull request #7 from …` is skipped — that part is handled. The
risk is what gets counted *instead*: merging a feature branch without squashing puts
its individual commits in the range on their own account, and those are
work-in-progress subjects nobody validated. Six commits reading "wip" and "fix typo"
contribute nothing bumpable, and the release comes out as a patch.

Squashing collapses the pull request into one commit whose subject is the title the
**PR title** check already validated. One deliberate sentence per change.

#### Why a merge commit into `production`

This is the case the repository-wide "squash only" advice used to get wrong, and it is
worth being precise about because the failure is invisible.

Squashing `main` into `production` creates **one new commit** there, whose subject is
the release pull request's title — something like `chore(release): publish …`. The
`feat:` commit that `main` carries is not an ancestor of that new commit, so it is not
in `last_tag..HEAD` at all. The version calculation then finds nothing bumpable and
falls back to a patch, which is its documented behaviour for exactly this situation.

A minor release silently ships as a patch, and the release notes come out empty.

A merge commit keeps `main`'s commits in `production`'s history. The merge itself is
skipped by `--no-merges`, the commits it brought in are counted, and the `feat:`
subject produces the minor bump it should.

#### The failure mode in one line

Neither mistake breaks loudly. The release simply comes out as a patch with an
empty-looking changelog, and the cause is three settings away from where you are
looking.

### c. Let the release job create releases

**Settings → Actions → General → Workflow permissions** → *Read and write
permissions*. Without it, `gh release create` fails with a 403 after all three builds
have already run, which is a slow way to find out.

### d. Require the checks to pass

Two rulesets, because the two branch kinds need different checks. **A check can only
be required on a branch where the workflow producing it actually runs** — require one
that cannot report and the pull request waits for it forever.

**Ruleset 1 — targeting `main` and `develop`.** Require a pull request, and:

```
Pull request title
Secrets and hygiene
Linux · x86_64 · GCC
Windows · x64 · MSVC
macOS · Apple Silicon · Clang
```

**Ruleset 2 — targeting `production`.** The same four, plus the packaging jobs,
because the point of the production branch is that it ships:

```
Pull request title
Secrets and hygiene
Linux · x86_64 · GCC
Windows · x64 · MSVC
macOS · Apple Silicon · Clang
Read version
Windows installer
macOS disk image
Linux AppImage
```

Those last four come from `release.yml`, which runs on a pull request into
`production` as well as on the push that merges it — that is why they can be required
here and nowhere else.

**Never require these two:**

| Check | Why not |
|---|---|
| *Compiler warnings* | Advisory, `continue-on-error: true`. Reports success regardless, so requiring it protects nothing. |
| *Publish the release* | Skipped on pull requests by design. A skipped job reports as **skipped**, not success, so requiring it deadlocks the PR permanently. |

The check names come from each job's `name:`. Change one in the workflow and the
ruleset silently stops matching, which looks like protection and is not.

> **If a check sits at "Expected — Waiting for status to be reported" forever**, it is
> required on a branch where its workflow does not run. That is not a stuck runner and
> re-running will not clear it; either the trigger has to be widened or the
> requirement removed.

---

## 4. Cutting a release

Three channels, one workflow. The design goal is that a package can be **installed and
tested before a version exists**, because finding a bug any later means having already
published it.

| Trigger | Builds | Publishes | Version |
|---|---|---|---|
| Push to any branch | `ci.yml`: 3 platforms + every test | — | — |
| **PR → `main`** | + all three packages | Build artifacts, labelled with the PR number and commit | `0.9.0`, file name carries `-test-pr42-<sha>` |
| **Merge to `main`** | + all three packages | **Pre-release** | `v0.9.0-rc.N` |
| **Promote** (manual) | nothing — reuses the tested bytes | **Release**, and moves `production` | `v0.9.0` |

### Day to day

1. Work on a branch. Every push gets the full three-platform build and test run.
2. Open a pull request into `main`. The packaging jobs run and a bot comment appears on
   the PR linking straight to the artifacts. Install one and try it.
3. Merge. That publishes `v0.9.0-rc.1`, downloadable from the releases page and marked
   **Pre-release**. Merge again later and you get `rc.2`, and so on.
4. When an rc has been tested on the platforms you care about:
   **Actions → Release → Run workflow → Promote**.

### Why promoting does not rebuild

Because the release would then contain bytes nobody installed. A rebuild from the same
commit is very probably identical, and a release should not rest on "very probably".
The promote job downloads the pre-release's own files and re-uploads them under the new
tag, so what ships is what was tested.

It also tags the **commit the pre-release was built from**, not whatever `main` is at
the time. Those differ as soon as anything is merged while an rc is being tested, and
tagging the newer commit would attach the release to code those binaries were not built
from.

### Telling builds apart

A pre-release cannot put `-rc.3` in its version number: `project(MyNAS VERSION ...)`
accepts only `MAJOR.MINOR.PATCH` and fails to configure on anything else. So three
candidates of 0.9.0 would all report themselves as 0.9.0.

`NESTDRIVE_BUILD_ID` carries the difference instead — `rc.3+b99f351`, or
`test-pr42+b99f351` — and `main()` logs it at startup, next to the TLS backend. So a
problem reported from a test build can be tied to the exact build that produced it:
**Settings → Advanced → View recent log**.

### What `production` is now

A pointer to the last published commit, moved by the promote job, so a hotfix has a
known-good place to branch from. **It is no longer a trigger and nothing is built from
it.**

Rolling back a bad release does not need it: every earlier release stays downloadable on
the releases page for ever, so going back means installing the previous one.

### Controlling the number

Through the commit messages, which is the point. If a release should be a minor rather
than a patch, the work needs a `feat:` commit in it; if a `fix:` is really a feature,
say so when committing rather than correcting a version afterwards.

To know what the version will be before merging, read it off the run — the `Read
version` job writes the numbers and the reasoning to the workflow summary — or ask
locally:

```sh
sh scripts/next-version.sh --explain     # 0.9.0, with its verdict on every commit
sh scripts/next-version.sh --rc          # 0.9.0-rc.3
```

Pre-release tags are deliberately excluded from every calculation. They accumulate
between releases and are the newest tags in the repository while an rc is being tested,
so taking one as the baseline would read `v0.9.0-rc.3` as version 0.9.0 and compute the
next release from the wrong range — silently.

### Re-running a failed release

`workflow_dispatch` on `main`. Because the version comes from the tags, a run that
failed before publishing left no tag behind, so the recalculated version is the same
one and the re-run is genuinely a retry.

A promotion onto a tag that already exists is **refused**, not clobbered. `main` and
`production` have been out of step before, and a version computed from `main`'s history
can name a tag that was cut from `production`; losing a published binary that way is not
recoverable.

### CHANGELOG.md

Generated by `scripts/changelog.sh` from the release tags and the commits between them,
using the same grouping as the release notes, so the two cannot disagree.

`ci.yml` checks it against the tags on every push, which catches both an entry added by
hand — the next release would silently overwrite it — and a release whose changelog was
never regenerated.

It lists **released versions only**. An "Unreleased" section would change with every
commit, so a tracked file containing one is out of date the moment anybody commits
anything, and the check above would fail on every pull request. Work that is committed
and not yet released is described by the current pre-release's notes instead.

The promote job regenerates and commits it. That is the one thing in this pipeline
written back to a tracked file, and the exception is deliberate: the tag it describes
does not exist until the release is published, so it cannot be generated by the pull
request that leads to it. It is derived, not authored — CI verifies it — so that commit
can only bring the file into line with what is already true.

---

## 4b. Repository settings this needs

Four things, none of which the workflow can set for itself.

| Setting | Where | Value |
|---|---|---|
| Allowed merge methods | Settings → General → Pull Requests | Squash **and** merge commits; rebase off |
| Default squash message | same page | **Pull request title** |
| `main` merge method | Rulesets → `main` | Squash only |
| `production` push | Rulesets → `production` | Must permit a force push from Actions |

**Why the squash message matters.** Merges into `main` are squashed, so the commit that
lands is the **pull request title** — not the individual commit subjects on the branch.
That title is what `next-version.sh` reads and what the changelog is built from, so it
is checked by `.github/workflows/pr-title.yml`. If the default squash message is left as
"Default message", GitHub writes the branch's commit list instead and the version
calculation reads something nobody wrote deliberately.

**Why `production` needs force pushes.** The promote job moves it to the released
commit with `--force-with-lease`. The lease means a push is refused if somebody else has
pushed since the job read the branch, so this is not the blunt instrument it sounds
like — but the ruleset still has to allow it.

**If `main` is protected against direct pushes**, the changelog commit at the end of a
promotion will be refused. Add the workflow as a bypass actor rather than opening the
branch up.

### Never merge `main` back into a squashed branch

After a pull request is squash-merged, `main` holds one commit with no shared ancestry
with the branch it came from. Merging `main` back into that branch therefore conflicts
on whole files — every file either side touched, with no common base to resolve
against. This has cost an afternoon once already.

Delete the branch after merging. If it needs to continue, branch fresh from `main` and
cherry-pick.

---
## 5. Code signing — where this actually stands

**The binaries are not signed.** Users will see a warning on Windows and macOS, and
this is worth being plain about rather than discovering through a support question.

| Platform | What the user sees | How they get past it |
|---|---|---|
| Windows | SmartScreen: "Windows protected your PC" | **More info → Run anyway** |
| macOS | "is not verified", offering only **Move to Bin** | **System Settings → Privacy & Security → Open Anyway** |
| Linux | nothing — AppImages are not gatekept | `chmod +x` and run |

There is one signature in the pipeline, and it is doing a different job. The macOS
build runs `codesign --sign -`, an **ad-hoc** signature that proves nothing about who
built it. It is there because on Apple Silicon the kernel refuses to execute an arm64
binary with no valid signature at all. It has to run *after* `macdeployqt`, which
rewrites every rpath in the bundle and invalidates whatever the linker left behind.

**The right-click → Open workaround no longer exists.** It was documented here and in
the README and it was wrong: Apple removed that path for unsigned applications in
macOS 15, and on macOS 26 the first dialog offers only *Move to Bin*. The route now is
**System Settings → Privacy & Security → Open Anyway**, which appears only after the
launch has been refused once. Anyone told to right-click will conclude the download is
broken, so this correction matters more than it looks.

Removing the warnings entirely costs money and is not a code change:

- **macOS** — an Apple Developer Program membership (99 USD/year) for a Developer ID
  certificate, then notarisation: upload the `.dmg` to Apple, wait for a scan, staple
  the ticket. Roughly 20 lines of workflow and three repository secrets.
- **Windows** — an OV code-signing certificate (~200-400 USD/year, on a hardware token
  or a cloud HSM, since 2023 rules forbid exportable keys). An OV certificate still
  shows SmartScreen warnings until the signature builds reputation; EV certificates
  skip that and cost more.

Worth doing before asking strangers to install this. Not worth doing to install it
yourself.

---

## 6. What is not covered, honestly

**These workflows have never run.** They are written against GitHub's documented
runner images and verified as far as a local machine allows — the CMake install rules,
the deployed Windows tree, and CPack were all run and checked here, and the full suite
is green on MinGW 13.1 and MSVC 14.50. The parts that only exist on GitHub's runners
cannot be verified from here. Expect the first run on each platform to need a fix.

The likeliest places:

- **`jurplel/install-qt-action` and Qt 6.10.3.** If `aqtinstall` does not offer that
  exact patch version for a platform, the step fails early and clearly. Dropping to
  `6.10` or `6.9.*` in both workflows is the fix.
- ~~**The macOS and Linux builds have never been compiled at all.**~~ They have now,
  and the first run found four things — see §8. Linux and Windows are green; macOS
  needed three fixes.
- **`linuxdeploy-plugin-qt` and the SQLite driver.** `EXTRA_QT_PLUGINS` names
  `sqldrivers` explicitly because the plugin cannot infer it, and the failure is
  invisible: the AppImage starts, `Qt6::Sql` loads with no driver, and the database
  never opens. If the Linux build runs but thumbnails and accounts do not work, this
  is the first thing to check.
- **`ubuntu-latest` sets the glibc floor.** The AppImage will not run on a
  distribution older than the runner's glibc. Pinning the release job to the oldest
  supported `ubuntu-*` label widens compatibility; it is not pinned now because
  retired labels fail the whole workflow, which is a worse first experience than a
  narrower floor.

### Not in the pipeline on purpose

- **ffmpeg is not bundled.** It is a large dependency with licensing that varies by
  build configuration, and only video features need it — everything else works without
  it. `config.ini.example` documents installing it per platform.
- **The Linux AppImage carries only the SQLite driver.** Qt ships MySQL, PostgreSQL,
  ODBC, Oracle, Firebird and Mimer drivers alongside it, each linking a client library
  for a server this application never speaks to — `src/db/Database.cpp` only ever
  calls `addDatabase("QSQLITE")`. They are pruned before packaging, which is also the
  only way linuxdeploy completes: it treats any plugin's missing dependency as fatal.
- **The Linux AppImage has no TIFF support.** Qt 6.10's prebuilt Linux binaries are
  built on Ubuntu 22.04 and its TIFF plugin links `libtiff.so.5`; `ubuntu-latest` is
  24.04, which ships `libtiff.so.6` and has no `libtiff5` package at all. The plugin
  is removed before packaging, because a missing dependency is fatal to linuxdeploy.

  TIFF photos still list, download and open normally — only the thumbnail is missing,
  by the same path a machine without ffmpeg takes for video.

  The alternatives were both worse. Pinning `ubuntu-22.04` works today and fails
  outright the day GitHub retires the label. Symlinking `libtiff.so.5` to `.so.6`
  would load a plugin against an ABI it was not built for, trading a build failure
  for a crash in front of a user. If TIFF thumbnails become worth having on Linux,
  the real fix is building Qt from source against 24.04, which is a much larger
  undertaking than the feature justifies.
- **`cert.pem` and `key.pem` are not packaged.** Shipping one private key to every
  downloader would mean every install shared it, which is worse than no certificate
  because it looks like encryption and is not. A fresh install serves plain HTTP on
  the LAN until the owner sets up one of the paths in
  [REMOTE-ACCESS.md](REMOTE-ACCESS.md).
- **No integration test against a real router or a real ISP.** UPnP discovery,
  `AddPortMapping` and the Tailscale certificate path cannot be exercised on a GitHub
  runner. Those remain manual, per REMOTE-ACCESS.md §4-5.

---

## 7. A test that the pipeline would have hidden

Worth recording, because it is the exact failure mode CI is supposed to prevent and
instead would have caused.

Two suites — `tst_tailscale` and `tst_certrenewer` — asked "what happens when
Tailscale is not installed?" by pointing the wrapper at a path that does not exist.
But `core::Tailscale::resolveExecutable()` falls back deliberately: an unrunnable
configured path is a misconfiguration, and the useful response is to look in the usual
places. So those tests were really asking about the machine running them, and they
passed only because no machine here had Tailscale on it.

Then one did, and both failed with no code change behind them.

The dangerous part is the direction. **GitHub's runners have no Tailscale either**, so
the pipeline would have been green while the author's own machine was red — and the
obvious conclusion from that, "CI is right, my machine is odd", is the wrong one.

The fix is `tests/fixtures/NoTailscaleOnPath.h`: empty `PATH` for the duration of the
test, so resolution genuinely finds nothing and the test asks its intended question
everywhere. A second test now covers the fallback itself, by putting the fixture *on*
`PATH` under the name the resolver looks for.

The general rule: **a test whose result depends on what is installed outside the
repository is not a test, it is a measurement of the machine.** If CI and a developer
machine disagree, suspect that before suspecting either one.

---

## 8. What the first three-platform run actually found

Four defects, in one run, none of which two years of Windows testing had surfaced.
Recorded because the pattern matters more than the individual bugs.

### a. Linux would not compile — `tools/bench/main.cpp`

`sysconf(_SC_PAGESIZE)` in the `Q_OS_LINUX` branch with no `<unistd.h>`.
`HardwareTier.cpp` had always included it; bench never had to.

Worth noting where this did *not* fail: `release.yml` passes
`-DNESTDRIVE_BUILD_BENCH=OFF`, so a release from `production` would have packaged
Linux successfully while the measurement harness was broken. The gate caught something
the publishing path does not look at.

### b. Folder permissions could be bypassed — `FileRouter::nasRelativePath()`

**The serious one.** macOS's `/var` is a symlink to `/private/var`, so
`canonicalFilePath()` returns `/private/var/...` while the configured root stays
`/var/...`. The code stripped only the configured root, so nothing matched and the
full absolute filesystem path survived.

That path is what folder permissions are matched against. Unstripped, a rule written
for `/Private` no longer covers the request, `auth::resolve()` finds no matching
prefix, and Rule 4 grants the role default — **read and write for Admin and Family.**
An explicit `PermLevel::None` denial on a subfolder stopped applying. Guests fail
closed, so the exposure was bounded to roles that already have broad access, but a
deny rule that silently stops being a deny rule is a security bug.

**It is not a macOS bug.** Any library root reached through a symlink lands in the
same state — `~/Drive` pointing at an external volume, `/home` symlinked on some
distributions. macOS is only where it happens every single time.

Fixed with `http::stripRoot(configuredRoot, canonicalRoot, absolutePath)`, which tries
both forms longest-first — one root can legitimately contain the other, and stripping
the shorter leaves a fragment that becomes its own permission prefix. Kept pure and
string-only so all seven cases run on Windows, where the bug cannot be reproduced.

### c. The scanner tests used a third path form — `tst_thumbnailscanner`

`ThumbnailScanner::start()` enqueues `m_rootCanonical`, so every path it gives the
cache has links resolved, and `ThumbnailCache` keys on the string it is handed. The
test looked up `QTemporaryDir::path()`, which on macOS is the `/var` form. Warming
wrote `/private/var/...` keys; every `hit()` after a scan missed.

Unlike (b) this was only a test bug: `resolveSafe()` returns canonical paths too, so
in production the server's lookups and the scanner's writes already agreed. The test
was the only party using an unresolved path.

### d. A test asserted a platform fact as a universal one — `tst_thumbnailcache`

`QVERIFY(!m_cache->canGenerateFor("photo.heic"))` — true on Windows, false on macOS,
because macOS ships a HEIF image plugin with Qt. So on a Mac, HEIC photos get
thumbnails with no ffmpeg at all. That is a feature; the test called it a failure.

Now derived from `QImageReader::supportedImageFormats()`, so it tracks what the
machine can do rather than what one machine could.

### e. The macOS package was not a package — `CMakeLists.txt`

Unlike the four above, this was in the packaging rules themselves rather than in
pre-existing code. `MACOSX_BUNDLE` was never set on the target, because the comment
beside it asserted that `qt_add_executable()` sets it on Apple platforms. It only does
so when the project has called `qt_standard_project_setup()`, which this one does not.

Every `MACOSX_BUNDLE_*` variable was therefore inert — they populate an Info.plist
that was never generated — and the install produced `bin/MyNAS`, a bare Unix
executable with no Qt beside it.

The instructive part is how quiet it was. `cmake --install` **succeeded**, reporting
only a note: *"Skipping runtime deployment steps ... Executable targets have to be app
bundles"* — which reads as a limitation of Qt rather than a missing property here. And
the gate passed it, because the gate asked only whether an executable existed.

So the check was wrong too, and that is the more durable fix: each platform now
asserts the **Qt runtime** landed, not just the binary. Matched by substring, since
whether Qt arrives as `QtCore.framework` or `libQt6Core.6.dylib` is a property of the
Qt build and not something this project should assert a spelling for.

### f. The Linux package would not assemble — Qt plugins for software nobody installed

Found by the first `production` run, in `release.yml` rather than in `ci.yml` —
`ci.yml` stops at `cmake --install`, and this only happens when linuxdeploy walks the
Qt plugin tree. **linuxdeploy's Qt plugin deploys every plugin in a module's
directory and treats any one missing dependency as fatal to the whole run.**

`libqtiff.so` wants `libtiff.so.5`; `ubuntu-latest` has `.so.6` and packages no
`libtiff5`. See §6 for that one, which is a genuine feature loss.

**The first fix was too narrow, and that is the lesson.** It deleted `libqtiff.so` and
nothing else — a fix for the failure in front of it rather than for the reason the
failure existed. The next run failed on `libqsqlmysql.so` wanting
`libmysqlclient.so.21`, and behind that sat the PostgreSQL, ODBC, Oracle, Firebird and
Mimer drivers with exactly the same problem each. One CI round per driver is not a
strategy; the second attempt would have been the first of six.

The general shape, once stated, answers all of them at once: **Qt ships plugins for
software that is not installed and that this application would never speak to.**
`src/db/Database.cpp` only ever calls `addDatabase("QSQLITE")` — there is no code path
to any other backend — so every other driver is pruned before deployment. That is not
a workaround; a MySQL client library in the package would be weight that could never
be used.

Worth separating the two cases, because they are not the same kind of thing:

| Removed | Why | Cost |
|---|---|---|
| Every SQL driver but SQLite | The application cannot use them | none |
| `libqtiff.so` | Its dependency is unavailable on 24.04 | TIFF thumbnails |

The step now prints the plugin set that survives, so a future missing dependency can
be read against what was actually offered instead of guessed at.

The same log also showed a mistake of mine that had been silently doing nothing:

```
WARNING: Using deprecated EXTRA_QT_PLUGINS env var (renamed to EXTRA_QT_MODULES)
Found Qt modules: core dbus gui network sql widgets
Extra Qt modules:
```

`EXTRA_QT_PLUGINS="sqldrivers;imageformats"` was wrong twice: the variable had been
renamed, and it takes Qt *module* names, not plugin directory names. It resolved to
nothing — and it had never been needed, because the plugin reads the modules off the
binary and `sqldrivers` comes with `sql`, `imageformats` with `gui`. Naming them again
created something to get wrong and nothing to gain. Removed.

**Two checks were added as a result**, because the thing that nearly shipped here was
not the TIFF plugin but the absence of any test that the package works:

- a static assertion that the platform, SQLite and WebP plugins are in the AppDir
- a **smoke test that actually runs the AppImage** under `xvfb` and requires it to
  still be alive twelve seconds later

`xvfb` rather than `QT_QPA_PLATFORM=offscreen` is deliberate. Offscreen skips the
`xcb` platform plugin, which is the single most likely thing to be missing a
dependency — so an offscreen run would happily pass a package no real desktop could
start.
### The pattern

Four of the six are the same mistake in different clothes: **code that is correct
assumed its environment was the only environment.** A path form, an installed plugin,
an available header, a shared library's soname.

The other two, (e) and (f), are a different and more uncomfortable lesson: **a gate
that only checks for the thing it expects to find will pass a build that is missing
everything else.** Both were caught by a human reading a log, not by a check — (e)
because the install step emitted a note and exited 0, (f) because a deprecated
environment variable had been doing nothing for weeks and said so in a line nobody
had read.

So it is worth asking of any new check what a *broken* result would look like, and
whether the check could tell the difference. That question is what produced the
AppImage smoke test, which is the only thing in either workflow that proves the
product runs rather than that it assembled.

Together with §7's Tailscale case, the rule generalises:

> If a check can give different answers on two machines, it must be told which answer
> to expect, or it is measuring the machine rather than the code.

And the corollary, which is the one that costs real time: **when CI and a developer
machine disagree, neither is automatically right.** Three times here the developer
machine was wrong (b, e and f); twice CI was testing something the author never
intended to assert (c and d).


---

## 9. What the first real installs found

The three-platform run in §8 proved the packages assembled and ran. Installing them
on a Windows and a macOS machine found four more defects, and the pattern this time
is different: **not one of them could have been caught by any check in either
workflow.** All four are about the environment an *installed* build runs in, which is
the one thing CI never exercises — CI builds, installs into a scratch prefix it owns,
and runs the binary as the user that built it.

### a. The settings file was in a directory nobody could write

`AppConfig` read and wrote `config.ini` beside the executable. On the installed
Windows build that is `C:\Program Files\NestDrive`, which a standard account cannot
write, so:

- the starter file was never created — the real install had **no `config.ini` at
  all**, which is how this was confirmed;
- every `save()` failed, and nothing looked at the return value, so a setting changed
  in the window was forgotten at the next launch with no error anywhere;
- there was consequently no file to hand-edit either, which was the only documented
  way to change most settings.

A macOS `.app` bundle is signed payload and a Linux AppImage mount is read-only, so
the same code was wrong on all three for three different reasons. It now lives beside
the database in the per-user data directory, with a one-time import from either old
location. See `tests/tst_appconfig.cpp`.

### b. Automatic HTTPS could never have worked on Windows

The same bug one layer down, and the more serious half. `Remote/tailscaleCertPath`
defaults to the *relative* `tailscale-cert.pem`, and `core::resolveTlsPath()` resolved
relative paths against the executable's directory. So on the installed build
`tailscale cert` was asked to write into Program Files and refused for lack of
permission — on a machine where Tailscale was installed, signed in, and the tailnet
had HTTPS certificates enabled. The server went on serving plain `http://` over its
`.ts.net` name with the reason visible nowhere.

Relative TLS paths now fall back to the per-user directory when nothing of that name
sits beside the executable. Verified by running the new build on the reporting
machine, which produced a real certificate for its own MagicDNS name in
`%APPDATA%\NestDrive\` — the first time that write had ever succeeded there.

### c. `useHttps=true` stopped the server starting

Reported as "my app should serve https instead of http", and the setting that looks
like it does that made things worse. `MainWindow::onToggleServer()` read `useHttps`
first and, when true, used `Server/certPath` — default `cert.pem`, which a release
deliberately does not ship. The server refused to start, naming a file the owner had
never been told to create. Where the file did exist it was a certificate for a public
hostname, which cannot cover a `.ts.net` name, so every browser refused it.

Now in `core::chooseTls()`, pure, with every combination in
`tests/tst_tlsselection.cpp`. Worth noting what moved the needle: the fix was not
clever, it was *reachable*. The decision had been four lines inside a GUI slot, where
no test could see it, for two releases.

### d. The installer could not replace a running NestDrive

```
Error opening file for writing:
C:\Program Files\NestDrive\MyNAS.exe
```

Windows will not overwrite a running executable, and NestDrive is a program that is
routinely running when its own upgrade starts: closing the window leaves it in the
notification area. `CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL` does not help — the
old uninstaller's `Delete` of a locked file fails *silently*, so the install proceeds
and hits the same lock a moment later with a message that explains none of this.

`CPACK_NSIS_EXTRA_PREINSTALL_COMMANDS` now detects it with `taskkill`'s exit code,
asks, and force-closes. `taskkill` rather than the `nsProcess` plugin because every
packaging step added here that needed something installed on the runner has broken a
release.

### What this says about the checks

§8's lesson was that a check which can give different answers on two machines must be
told which to expect. This round's is narrower and more awkward:

> Three of these four are the same bug — code that assumed its own directory was
> writable — and no amount of testing *as the user who built it* could have found any
> of them.

The gap is not a missing assertion, it is a missing environment. A check with real
teeth would install the package as an unprivileged user on a machine that did not
build it, start the application, change a setting, restart it, and assert the setting
survived. That is a different shape of job from anything in these workflows and is
not being added on the strength of one release; it is written down here so that the
next time this class of bug appears, the second instance is recognised as a class
rather than debugged as a novelty.

### e. The build failed in the IDE and nowhere else

Not an install bug, but it belongs with them, because the reason nothing caught it is
the same shape.

```
[ 83%] Generating the Windows application icon from packaging/nestdrive.svg
jom: ...\CMakeFiles\MyNAS.dir\build.make [nestdrive.ico] Error 2
```

`nestdrive_mkicon` is the only build step in the project that *runs* a freshly-built
Qt application, so on Windows it needs `Qt6Core.dll` and `Qt6Gui.dll` resolvable by
the loader before `main()`. Everything else Qt-related in the build — `moc`, `uic`,
`rcc` — is invoked by absolute path, so nothing else requires Qt's `bin` directory on
`PATH`, and **Qt Creator's build step does not put it there.**

The failure reports nothing useful by construction: the process never starts, and a
loader error is not something the program can print. `jom` turns that into `Error 2`
on a line that scrolls away under a parallel build, which is why the first report of
it was a log tail showing only successful links.

Fixed by wrapping the command in `cmake -E env` with Qt's `bin` **prepended** to
`PATH` — prepended rather than replacing it, because a MinGW toolchain also needs
`libgcc`, `libstdc++` and `libwinpthread` from the compiler's own `bin`, and
replacing `PATH` outright would trade this failure for that one.

Why neither CI nor local verification could see it:

| Where | Qt on `PATH`? | Result |
|---|---|---|
| `.github/workflows/ci.yml` | yes — `install-qt-action` puts it there | passes |
| A developer shell | yes — you add it to run `ctest` at all | passes |
| Qt Creator's build step | **no** | fails at 83% |

So the project had a build configuration that every check passed and the IDE could
not complete, and the only environment that exercised the broken path was the one
nobody automated. Verified by rebuilding the Qt Creator configuration — MSVC Debug,
NMake Makefiles JOM — with Qt deliberately removed from `PATH`, and separately
confirming the Ninja Release builds on both toolchains still work.

The lesson is §8's, turned around. There it was: a check that can give different
answers on two machines must be told which to expect. Here it is the complement:

> A check that only ever runs in one environment is a statement about that
> environment. `PATH` is an input to this build, and it was never varied.

### f. A crash with no stack, and how it was actually found

Reported as "I switched the method from Tailscale to Public link and the application
crashed", with a Qt Creator log whose last line was an ordinary status message. Worth
recording for the method rather than the bug, because three of the four obvious moves
were dead ends.

**What did not work.** Reading the async code found nothing: every `connect()` in
`UpnpClient`, `ConnectionCheck` and `DdnsUpdater` correctly passes a context object,
so none of them can outlive its receiver. Running the same binary from a shell did not
crash. Driving the method selector from a timer — 120 switches, then 16 slower cycles
that let every network round trip complete — did not crash. A `gdb` run produced no
stack, because MinGW's Qt has no debug libraries and the fault was in `Qt6Cored.dll`.

**What worked** was asking the operating system. Windows records real crashes whether
or not anything was attached:

```
Faulting application name: MyNAS.exe
Faulting module name:      Qt6Cored.dll
Exception code:            0xc0000005
Fault offset:              0x0000000000350426
```

Two crashes, the same fault bucket, so one site. Qt ships `Qt6Cored.pdb` beside the
DLL, and MSVC ships `llvm-symbolizer`, so the offset resolves without a debugger —
adding the x64 preferred base to the reported offset:

```
llvm-symbolizer --obj=Qt6Cored.dll 0x180350426
  doActivate<0>(QObject*, int, void**)
  qtbase/src/corelib/kernel/qobject.cpp:4155
```

That is Qt's signal-delivery loop. An access violation inside it means an object was
destroyed while one of its signals was still being delivered: the stack unwinds into a
connection list that has been freed.

It also explains why none of the reproduction attempts worked. The timer-driven
switches all ran from a clean stack, which is the one condition under which the bug
cannot happen.

**The fix is structural rather than a patch to one path.**
`MainWindow::setUpRemoteAccess()` destroyed four objects, two with signals connected to
the window and outstanding network work, and it was reachable from a combo box signal,
from the Settings dialog closing, and from anything in between that pumps events — a
blocking `tailscale cert`, a modal message box. Auditing every path for ever is not a
plan. The rebuild is now deferred onto a clean stack through the event loop, so there
is no emission in progress to corrupt and the question stops needing an answer. The
two network objects are additionally disconnected and handed to `deleteLater()`,
because destroying a `QNetworkAccessManager` under an in-flight reply is its own
documented hazard.

Three more re-entrancy defects were found by reading once the shape was known:
`ConnectionCheck::conclude()` could emit `finished` twice, since three different
`UpnpClient` signals reach it; the `certificateRenewed` handler called
`refreshRemoteStatus()`, re-entering `checkNow()` on the renewer that was emitting;
and the Remote access dialog's Re-check called its own function recursively, leaving
one nested event loop and one live dialog per press.

> The generalisable part: **a crash inside `QMetaObject::activate` is never about the
> `connect()` you are looking at.** It is about what gets destroyed while a signal is
> in flight, and the fix belongs at the destruction site, not the connection site.

And the tooling note, which cost the most time here: when a Windows crash cannot be
reproduced under a debugger, the Application event log plus the shipped `.pdb` and
`llvm-symbolizer` will name the function anyway. That is five minutes of work and it
should have been the first move, not the fifth.
