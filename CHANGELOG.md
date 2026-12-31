# Changelog

All notable changes to zmail. The version is the single
`project(zmail VERSION x.y.z)` in `CMakeLists.txt`; every pull request bumps it
([semantic versioning](https://semver.org/): patch for fixes and documentation,
minor for features) and adds an entry here. Releases are tagged `vX.Y.Z`,
published by `.github/workflows/release.yml` and signed with minisign (see
[docs/RELEASING.md](docs/RELEASING.md)). Entries before 0.9.0 are in the README's
status paragraph and on the
[GitHub Releases](https://github.com/sbj-ee/zmail/releases) page.

## 1.5.2 - 2026-12-31

- Security: a sender could show someone else's address as their own by
  putting it in the display name (`"PayPal <service@paypal.com>"
  <someone@else.example>`), plain or encoded. zmail took the first address it
  found, so the message header, replies, the remote-image allow-list and the
  spoofing warning all used the fake one. It now uses the real address, and the
  warning appears.
- Security: with an app-password account, a display name holding a quote mark
  (`6" Pipe Co`) could make zmail skip recipients, or deliver to an address
  hidden in the name. The message now goes to exactly the people it is
  addressed to.
- Viewer: fixed a freeze on HTML mail with thousands of unclosed tags such as
  `<title>`. Removing those elements now takes one pass over the message.

## 1.5.1 - 2026-12-23

- Viewer: fixed a permanent freeze on opening some HTML mail. When a message
  put tables straight inside another table, outside any cell (invalid, but
  browsers forgive it), Qt nested each one inside the one before: 23 in a row
  became 27 levels, and layout time doubles with every level. The nesting
  limit and the layout estimate counted only 8. Such tables now get a cell of
  their own before anything is counted, and that message lays out in about
  0.2 seconds.

## 1.5.0 - 2026-12-20

- Message header: right-click one person in **From**, **To**, **Cc** or
  **Bcc** to add them to Contacts or edit their contact. The menu is about
  the person under the pointer, not the whole line: a quoted display name
  with a comma in it ("Doe, Jane") stays one person. **Add to Contacts…**
  opens the New Contact dialog with that person's name (outer quotes
  removed) and address filled in; when the address is already in Contacts
  (letter case ignored), **Edit Contact…** opens that contact instead, so no
  duplicate is made. **Copy Email Address** copies just that person's
  address. A right-click that isn't on a person keeps the usual menu.

## 1.4.1 - 2026-12-19

- Compose: contact suggestions in **To**, **Cc** and **Bcc** now appear for the
  second, third and later recipients too, not only the first. Picking a
  suggestion (click, Enter or Tab) replaces only the address being typed and
  keeps the earlier recipients, with clean `, ` spacing; a quoted display name
  that contains a comma stays one recipient. An empty address after a comma,
  or no matches, closes the popup.

## 1.4.0 - 2026-12-12

- Status bar: an **activity envelope**. While zmail fetches mail (a sync,
  poll or other server work) an envelope flies in from the right and lands;
  while a message is being sent one flies out to the right. Both at once take
  turns. A flight that starts always finishes, so even a quick poll shows
  one; when idle it draws nothing and runs no timer. **View > Animate Mail
  Activity** turns it off (remembered; on by default). New `ui/ActivityEnvelope`.
- `SyncEngine::busyChanged(bool)` (Gmail and IMAP) and
  `Sender::sendingChanged(bool)` / `isSending()` (Gmail API and SMTP; draft
  saves don't count). A sender closed mid-send (sign out) stops the envelope.

## 1.3.2 - 2026-12-12

- Filters: when five filter programs are already running, the next ones now
  **wait their turn** instead of being skipped (up to 50 waiting; past that
  they are skipped). Turning *Let filters run programs* off drops whatever is
  still waiting. A catch-up sync after time offline no longer loses programs.
- Status bar: a filter program's problem (switch off, bad path, too many
  waiting) now follows the new-mail count ("3 new messages. ...") instead of
  replacing it, and a batch with several problems reports all of them, with
  the names of the filters whose program is not a full path to an executable.
- Each new message's filter input is built once, not twice.

## 1.3.1 - 2026-12-12

- Docs: `docs/PLAN.md` "Next" now lists tests for the biggest coverage gaps
  ahead of splitting the large files, encrypting the local cache, and the
  small clang-tidy leftovers. No change to zmail itself.

## 1.3.0 - 2026-12-12

- Filters: a rule can **run a program** when mail arrives. Built to be safe to
  leave on: it does nothing until *Let filters run programs* is ticked (kept
  in zmail's settings, so a rules file can't enable it); no shell (the
  program is an absolute path to an executable file, the arguments are plain
  words); the message is passed only in `ZMAIL_*` environment variables,
  never on the command line; at most five run at once, each is killed after
  a minute, and its output is dropped. Never run by Message > Filter
  Messages. New `core/RuleCommand`, with tests that run real scripts,
  including a subject full of shell syntax that stays text.

## 1.2.0 - 2026-12-12

- Sound: **Settings > Sounds > Quiet hours** mutes the new-mail sound between
  two times each day (a window may cross midnight, such as 22:00 to 07:00).
  It mutes a filter's own sound too; desktop notifications still appear. Off
  by default. New `core/QuietHours`.
- Filters: a **Label** condition. A rule can match a message's Gmail labels by
  name or id (`Promotions`, `Important`, `Receipts/2026`,
  `CATEGORY_PROMOTIONS`), which gives a label its own sound, or silence, or
  colour, or move. It applies to row colours, new mail and Message > Filter
  Messages alike. (`rules.json` loading knows the new field, so a Label
  filter is still one after a restart; a test saves and reloads one.)

## 1.1.8 - 2026-12-12

- Tidy: seven clang-tidy `performance-*` copy and move findings. Three
  copies became references or `take()` (`ContactsWindow`, `ImapSyncEngine`,
  `MainWindowMessageActions`, where `take()` also keeps the erased entry from
  being referenced), two `const` locals that blocked a return move are no
  longer `const` (`MailSession`, `SpellChecker`), one lambda captures `ids`
  instead of a second copy (`MainWindow`), and one `std::move` that never
  moved (`QQueue::enqueue` takes a const reference) is gone (`ImapClient`).
  No behaviour change.

## 1.1.7 - 2026-12-12

- Test: `QTest::qWaitFor` is `[[nodiscard]]`, and three places ignored its
  result, so a timeout went unnoticed (GCC's `-Wunused-result`, seen in the
  coverage build). `tst_smtp` and `tst_imapextras` now mark the send result
  as "timed out", as `Rig::send()` already did, and `dialogshot` warns with
  the line number. No change to zmail itself.

## 1.1.6 - 2026-12-12

- Hardening (no reachable failure today, found by clang-tidy):
  `MainWindow::updateSoundAction()` now returns early if the sound action
  isn't built yet (the constructor builds it, so it always is); the theme
  editor no longer dereferences the optional from `themeFileFor()` for the
  built-in themes (it is never empty for them); `applyPalettes()` goes through
  `defaultFont()` instead of assuming an earlier call recorded the default.
- Tidy: `Sender::transportFor` drops a redundant bound (a `static_assert`
  already guarantees it); `~ImapSyncEngine` names its own `stop()`.
- CI: `.clang-tidy` turns off three checks that were all noise
  (`performance-enum-size`, `performance-unnecessary-value-param` for the
  async `std::function` continuations, and the constant-product widening
  check). The coverage job now fails if line coverage of `src/` falls below
  88% (89.2% at 1.1.5).

## 1.1.5 - 2026-12-12

- CI: a new `Coverage` job builds with `-DZMAIL_COVERAGE=ON` (GCC + gcov),
  runs the whole ctest suite and publishes a gcovr summary, HTML report and
  Cobertura XML as an artifact. It reports only; there is no threshold yet.
- CI: a new `clang-tidy` job runs the checks in `.clang-tidy` over `src/` and
  uploads the findings. It is report-only for now (it doesn't fail the build)
  so the backlog can be worked down before it becomes a gate.
- Build: `ZMAIL_COVERAGE` option. No change to zmail itself.

## 1.1.4 - 2026-12-09

- Test: tst_imapextras `tooManyConnectionsBacksOffThenSyncs` failed now and
  then on busy CI runners. It read the retry wait and the limit after a
  polling wait, by which time the ~1.2 s (scaled) retry could already have
  fired and succeeded, and it waited for an idle signal that could already
  have come. It now records both when the engine reports the refusal, and
  counts idle signals instead of waiting for a new one. No change to zmail
  itself.

## 1.1.3 - 2026-12-08

- IMAP: a literal count from the server near 2^31 overflowed the response
  parser and sent it reading before the start of the response (a crash, or an
  out-of-bounds read in release builds). Literal lengths are now 64-bit and
  checked against what is left of the data without adding to them first.
- IMAP: one response is capped at `limits::kImapMaxResponseBytes` (twice
  Gmail's 50 MB receive limit). A server that announces a larger literal, or
  sends a longer line, has the connection closed at once instead of zmail
  buffering whatever it sends.
- IMAP: bytes arriving now count as progress, so a large message on a slow
  link no longer fails with "stopped answering" while it is still downloading.
- IMAP: a line with no end is no longer rescanned from the start on every
  read (quadratic work before the cap closed the connection): a read with no
  CRLF in it is only checked against the cap.
- IMAP: a connection that fails while it is opening (an oversized greeting, a
  timeout during sign-in) now finishes the open with the real reason. Before,
  an oversized greeting never called back, and a failure during LOGIN read as
  "IMAP sign-in failed".
- Fuzzing: new `fuzz_imapresponse` harness for `ImapClient::responseLength`
  (the response framing, split out of `takeResponse`) and `parseValues`, with
  a seed corpus, in CI alongside the other five.
- Tests: tst_imap covers huge literal counts, response framing under the cap,
  a live connection closed by an oversized literal (during LOGIN and as the
  greeting), and a slow literal dripped in over four timeouts' worth of time.

## 1.1.2 - 2026-10-31

- Accessibility: screen readers now announce names, and descriptions where
  useful, for the search box, mailbox tree, message list, message pane, status
  labels, the compose fields (To, From, Subject, Cc, Bcc, body, format,
  signature, priority, font, size meter), and the message view's banners and
  buttons.
- Test: tst_accessibility checks the names through QAccessible, and fails if
  any named text field, combo box or list in the main or compose window has
  no accessible name.

## 1.1.1

- docs/PLAN.md rewritten as the current plan: what shipped (IMAP and OAuth,
  in-house MIME parser, sanitizer + QTextBrowser), how that differs from the
  original plan, quality gates, and what's next.
- README: a "Local data and encryption" note. The cache is plaintext SQLite
  (folder 0700, database 0600); full-disk encryption is recommended.

## 1.1.0

- Messages of 256 KB or more are now parsed (sync engines), sanitized and
  prepared for layout (viewer) on a worker thread, so the window stays
  responsive on huge mail. SQLite access stays on the main thread. The viewer
  shows "Preparing message…" meanwhile, and a generation guard drops results
  for a message that is no longer selected. The final HtmlFit pass, which
  edits the live document, still runs on the UI thread.
- Tests: tst_offthread, plus tst_imap and tst_sync re-run with every message
  treated as large.

## 1.0.5

- **Searches with punctuation or a leading minus work again.** The search box
  could build a full-text query that SQLite rejects (`-spam invoice`, an
  address such as `ada@example.com`, `Q4)` or a stray quote),
  and the search then found nothing. Every word that isn't plain letters and
  digits is now quoted, and excluded words go after the wanted ones. Found by
  the new search-query fuzzer.
- **Fuzzing.** libFuzzer harnesses in `fuzz/` for the parsers that read
  untrusted input (raw MIME, Gmail API messages, the HTML sanitizer, calendar
  invitations and the search box), with small synthetic seed corpora. A new
  CI job builds them with clang, ASan and UBSan, runs the test suite and each
  seed corpus under that build, then runs every fuzzer for 60 seconds. See
  `fuzz/README.md`.
- **At most 1000 parts per multipart.** A hostile message with thousands of
  MIME parts is now read only that far.

## 1.0.4

- **A warning when Gmail couldn't confirm who sent a message.** zmail now reads
  the topmost `Authentication-Results` header, the one Gmail's own servers add
  (authserv-id `mx.google.com`), for its SPF, DKIM and DMARC results. Any
  other `Authentication-Results` header is ignored, because a sender can write
  one. When DMARC fails, or none of the three passes, the viewer shows a banner
  above the message. Mail with no such header (your own Sent mail, say) gets
  no banner.
- **A warning when the sender's name poses as another address.** If the
  display name looks like an email address or a domain (`"security@example.com"
  <x@example.net>`, `example.com <x@example.net>`) that isn't the real sender's,
  the same banner says so.
- Bodies cached by an older zmail are fetched again once, when next opened, so
  their header can be read.

## 1.0.3

- **Release builds are hardened explicitly.** The CMake build now asks for PIE,
  stack protector and stack-clash protection, `-fcf-protection` (x86), fortified
  libc calls, full RELRO and a non-executable stack (`ZMAIL_HARDEN`, on by
  default; off for sanitizer builds). Ubuntu's GCC already defaults to most of
  these; CI and the release build now check the finished binary with
  `tools/check-hardening.sh`, so a toolchain change can't drop one unnoticed.

## 1.0.2

- **No line breaks in outgoing addresses, whatever their source.** Address
  headers, the Message-ID, and the SMTP `MAIL FROM` / `RCPT TO` commands now drop
  control characters. The compose fields and `mailto:` links already did, but an
  address copied from a received message (a Reply-To, say) could have carried a
  CR/LF into a header or an SMTP command. Now it can't, wherever it came from.

## 1.0.1

- **Self-update only fetches from GitHub's release addresses.** The asset URLs in
  the release API reply are untrusted, so the downloader now refuses anything but
  `https://github.com/sbj-ee/zmail/releases/download/...` and follows a redirect
  only to https on `github.com` or `*.githubusercontent.com`. Downloads are also
  capped (64 KiB for `SHA256SUMS` and its signature, 512 MiB for the package) and
  cut off past that. The minisign and SHA-256 checks are unchanged and still
  decide what is installed.

## 1.0.0

- **First stable release.** No change to how zmail works from 0.9.3: the same
  app, with the version moved to 1.0.0 (window title, About, update checks,
  `zmail_1.0.0_amd64.deb`).
- **README for a public 1.0:** a feature overview, an Install section (download
  from Releases, check `SHA256SUMS.minisig` with key `DBC46B23C3AF0EF3` and the
  SHA-256, `apt install` the `.deb`), an app-password quick start, and the
  long per-version status paragraph replaced by a pointer to this changelog.
  The README no longer says Gmail is OAuth-only.
- **No personal or real-domain addresses in the docs or tests.** `docs/PLAN.md`
  no longer names a personal address; test fixtures and the screenshots made
  from them use `example.com` / `.example` addresses only (offscreen, fake
  servers, made-up mail).

## 0.9.3

- **Junk / Suspicious count matched by its list.** On an app-password (IMAP)
  account the sidebar could say `2 / 2` for Junk / Suspicious while the list
  said "No junk mail." and the status bar "Junk: 0 messages". The badge is the
  server's count for `[Gmail]/Spam` (IMAP `STATUS`), but the folder's mail was
  only fetched when the row was clicked: opening Junk another way (View ›
  Show Spam, a rebuild of the sidebar) showed the count over an empty list,
  and a full resync set Spam's mail aside and never read it again. Opening a
  mailbox in any way now loads its folder, and a full resync or reconnect
  reads again every folder zmail had opened, so the badge and the list come
  from the same folder. Tests: `tst_imapspam` `junkBadgeMatchesListFromShowSpam`,
  `junkListSurvivesFullResync`.

## 0.9.2

- **Release workflow fix.** The v0.9.1 tag built and tested fine but its
  Publish job failed (`cp: cannot stat 'dist/zmail-release-linux/...'`): with a
  single artifact, `actions/download-artifact` extracts it straight into `dist/`
  with no per-artifact subfolder. Publish now downloads the artifact by name
  into `dist/linux` and finds the `.deb` and `SHA256SUMS` wherever they landed,
  failing with a listing of `dist/` if either is missing. Publish also checks
  that the signed `SHA256SUMS` lists exactly the `.deb` it ships. No change to
  the app. Version 0.9.1 was tagged but never published; 0.9.2 is the first
  release signed with `DBC46B23C3AF0EF3`.

## 0.9.1 — tagged, not published (see 0.9.2)

- **zmail's own release key.** The updater now trusts minisign key
  `DBC46B23C3AF0EF3` (zmail's own, replacing the zterminal key `32960BBA77B36F1F`
  that 0.9.0 embedded), the key that `release.yml` signs releases with. 0.9.0 was
  never released; releases are checked against this key only. Docs
  (`docs/RELEASING.md`, README "Updates") name the new key. The real-signature
  test (a published zterminal `SHA256SUMS`, checked with a real minisign
  signature) now pins zterminal's key as a constant in the test instead of
  reading the embedded key, so it still proves real-minisign interoperability;
  new tests pin the embedded key's ID and public key bytes. No behaviour change
  otherwise.

## 0.9.0 — unreleased

- **Self-update**, the same as zterminal's. Help → Check for Updates… shows a
  newer release's version and notes with Install / Later / Skip This Version;
  Help → Check for Updates at Startup (on by default) checks quietly about once a
  day. Install downloads `SHA256SUMS` and `SHA256SUMS.minisig`, verifies the
  signature against the minisign key built into zmail, downloads
  `zmail_<version>_amd64.deb`, checks its SHA-256, runs
  `pkexec apt install` on a private re-verified copy (the system password prompt;
  no terminal needed), then offers Restart Now / Later (Restart asks "Save
  draft?" for any message still open). A release without a valid signature is
  never installed. Linux amd64 only.
- Release workflow (`.github/workflows/release.yml`): a `v*` tag builds, tests,
  packages, signs `SHA256SUMS` (`SHA256SUMS.minisig`) and publishes the release.
  Needs the repository secrets `MINISIGN_SECRET_KEY` and `MINISIGN_PASSWORD`
  (docs/RELEASING.md); without them it refuses to publish.
- Build/CI: libsodium (Ed25519 for the signature check). The `.deb` now depends
  on `libsodium23`.
- The old release-page prompt (`UpdateChecker`) is gone; its release-page URL
  check is now `isTrustedReleasePageUrl` (also rejects `.`/`..` path segments and
  anything outside `/sbj-ee/zmail/releases/`).
- Tests: `tst_update` (release JSON, versions, checksums, signatures, the whole
  check → download → verify → install → restart flow against a local fake
  GitHub), `tst_minisign` (real minisign output, a real signature published by
  the release key, tampering), the Help menu setting.
