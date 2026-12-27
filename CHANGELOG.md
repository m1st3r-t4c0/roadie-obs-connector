# Changelog

Windows release packages (DLL, ZIP, checksums, build report) are checked in under
[`releases/`](releases). Protocol details are in [docs/bridge-protocol.md](docs/bridge-protocol.md).

## 1.3.1 — no more OBS crash from the music app reader

- **Fixed: OBS could crash on Windows while a music app was closing or changing track** (Roadie #494).
  Windows can list an app and then answer nothing about its song. The connector used that empty
  answer, and OBS crashed. Now the song's position and length are unknown for that moment, and the
  connector reads them again on its next pass.
- **A fault in the music app reader now turns the connector off, not OBS.** The reader runs on its
  own thread, which the protection added in 1.2.0 did not cover.
- **Roadie's OBS actions come back on by themselves** when you update, if a crash in 1.3.0 turned
  them off.
- **Update from the dock.** This release changes only the connector, so the Update button installs it.

## 1.3.0 — Music Trivia: the song in your music app, and Roadie Muffle

- **Roadie can see the song playing in your own music app** on Windows: Spotify, Apple Music, a
  browser playing YouTube Music, or any app that shows in Windows' volume flyout. The connector
  reads the title, artist, album, cover, play status and position from Windows' media controls.
  Roadie never talks to Spotify for this. You pick the app once in Roadie; the choice is kept.
- **Roadie can press play, pause, next and previous** in that app, and open a playlist link in it
  (Spotify links and `spotify:` links, Apple Music, YouTube Music and YouTube only).
- **New audio filter: Roadie Muffle.** Add it to the source that carries your music (an Application
  Audio Capture of the music app is best). During Music Trivia, Roadie muffles the music while chat
  guesses and opens it up over the song. At rest it leaves the audio as it is.
- The OBS data the dock sends to Roadie now includes the music app's song (`media`) and every Roadie
  Muffle filter (`muffle`).
- **Update from the dock.** This release changes only the connector, so the Update button installs it.

## 1.2.0 — the connector stops instead of OBS

- **A fault in the Roadie connector turns the connector off, not OBS.** Everything OBS asks the
  connector to do (its timers, the dock page's events, OBS's own events, the mic level) now runs
  inside a fault fence. When the connector itself faults there, OBS keeps running: the connector
  stops for the rest of the session, the OBS log says where, and the fault goes to Roadie as a crash
  report marked _caught by Roadie_. A fault inside OBS or another plugin is not caught, because OBS
  may be holding its own locks then; OBS's crash handler deals with it as before.
- **After a crash in Roadie, OBS starts with Roadie's OBS features limited.** When OBS's last crash
  report shows the connector on the crashed thread, the next start keeps the dock page, Update and
  Back to the previous version, and turns off the mic level, stream health, the layout frame and
  Roadie's OBS actions. Stage's scene and layout events keep going. **Tools → Roadie Signal…** shows
  why, and has **Turn Roadie's OBS features back on**. An update turns them back on by itself.
- **Roadie can turn a connector version off.** When a release turns out to be bad, Roadie lists it,
  and docks on that version limit their connector within minutes, with no restart. Roadie then
  offers the fix, or Back to the previous version.
- The OBS data the dock sends to Roadie now says whether the connector is limited, and why
  (`safety`).
- **Update from the dock.** This release changes only the connector, so the Update button installs it.

## 1.1.5 — no more OBS crash when the dock page loses its frame

- **Fixed: OBS could crash on Windows while the Roadie Signal dock was open and nothing else was
  happening** (Roadie #428, #412). OBS's browser can lose the dock page with no warning, for
  example when the page's own process stops. The connector kept sending the mic level four times
  a second, and the next one crashed OBS. Now a message that finds no page is dropped, the OBS log
  says so (`the dock page had no frame; call dropped`), and the connector waits until the page is
  back. If the page does not come back by itself, the connector reloads it, at most once a minute,
  so Roadie gets OBS data again without restarting OBS.
- The OBS data the dock sends to Roadie now includes how many messages were dropped this way
  (`framelessCalls`).
- **Crash reports can now be read in full.** Each release keeps the debug symbols for its two
  files, so a crash report that names a Roadie file shows the exact place in the connector. The
  ZIPs do not change.
- **Update from the dock.** This release changes only the connector, so the Update button installs it.

## 1.1.4 — Roadie writes to Markdown sources

- **Set OBS text now works on Markdown sources** from the Markdown plugin, as well as Text (GDI+)
  and Text (FreeType 2). Roadie writes the step's text into the source, and the source draws it
  with its own font, colors and CSS. Write the step's text in Markdown: a blank line starts a new
  line on screen.
- A Markdown source set to read a file still says it reads from a file, because the Markdown plugin
  reloads the file over anything Roadie writes. Set it to Text in OBS.
- **Update from the dock.** This release changes only the connector, so the Update button installs it.

## 1.1.3 — fewer crashes from the Roadie Signal dock

- **Fixed: OBS could still crash on Windows while the dock page moved to another page** (Roadie
  #412, after #304). When the dock page signs in or reloads, OBS's browser can be without the page
  for a moment, and a call into it then crashes OBS. The dock page now says when it is about to
  leave, and the connector makes no call until the next page is there, however long the sign-in
  takes. Until now it waited at most three seconds.
- **The mic level goes to the dock page four times a second instead of ten**, with the loudest
  reading since the last one, so Signal activity misses no peak. Fewer calls into the page means
  fewer chances to meet that moment.
- **Crash reports keep what matters when they are long.** A report from an OBS with many threads
  used to be cut at 64 KB, and the list of loaded plugins never reached Roadie. Now the crashed
  thread and the loaded plugins come first, and other threads fill the rest.
- **Crash reports say which Roadie connector was running** when OBS crashed. Before, Roadie only
  knew the version that sent the report, which after an update is a newer one.
- **Update from the dock.** This release changes only the connector, so the Update button installs it.

## 1.1.2 — loads on OBS 32.2

- **Fixed: the dock never appeared on OBS 32.2 and newer.** OBS 32.2.0 changed how Windows looks
  for DLLs, and OBS plugin 1.0.0 could no longer open its connector. The OBS log said `core bundled
  did not load` and `no core could be loaded`. OBS plugin 1.0.1 loads the connector the same way
  OBS loads its own plugins, on every OBS from 30 on.
- **Reinstall once, by hand.** The fix is in the OBS plugin file, and the Update button only replaces
  the connector. Close OBS and extract the ZIP for your OBS version as for a new install.
- When the connector cannot load, the OBS log now says whether the file is missing or Windows
  refused it, with the path and the Windows error.
- **Fixed: OBS could crash on Windows while the dock page reloaded or a dialog was open** (Roadie
  #304). The connector now waits until the dock page has loaded again, any dialog has closed, and
  never calls into a page that is closing. Audio and status updates in that moment are skipped;
  command results wait and go once the page is ready. This also covers the dock's first page, while
  OBS is still opening it.
- **Fixed: stream health showed no encoder frames for multitrack streams** (Enhanced Broadcasting).
  Each track's encoder reads its own video, so the connector now adds up the frames of every track.
  A single-track stream reports the same numbers as before.
- **Fixed: Roadie got no OBS data while the Roadie Signal dock was closed.** OBS's browser starts a
  dock's page only the first time the dock is shown, so a dock that was closed when OBS started
  (unticked under **Docks**, or never placed) sent no scene, stream, audio or health data until it
  was opened. The connector now starts the page out of sight two seconds after OBS loads, and Roadie
  sees OBS whether or not the dock is open. A closed dock also signs itself in, like the page behind
  it. The OBS log says `the Roadie Signal dock is closed; starting … out of sight` when this happens.
- **New: Take an OBS screenshot works while you are not live.** Before, a screenshot step failed with
  "OBS is not live" whenever OBS was not streaming, so a run while offline never took one.

## 1.1.1 — the Update button works

- **Fixed: the dock's Update button.** On connector 1.0.0 and 1.1.0, pressing Update ended with "The
  plugin did not answer". From 1.1.1, Update downloads the new connector and it runs the next time
  OBS starts. Coming from 1.0.0 or 1.1.0, update by hand once (see **Update** below); every update
  after that is the button.
- Two ZIPs from now on: one for OBS 33 and newer, one for OBS 30 to 32, each laid out as the folder
  you extract it into.

For developers: the dock's `update-plugin` command now carries its target as `target`, because
`version` is the message format's own field. Connectors that read it list `update-core`.

## 1.1.0 — any OBS request, and where every source sits

Roadie connector 1.1.0; the OBS plugin (loader) stays 1.0.0. Tag `v1.1.0`. Delivered by the dock's
**Update** button; nobody reinstalls.

- **Two numbers** (t4c0, 2026-11-08). The **OBS plugin** is the loader people install by hand; it
  keeps its own number (1.0.0) and changes only when a change needs a reinstall. The **Roadie
  connector** is the core the Update button downloads; this release and every one after it raise
  only that number. Tools → Roadie Signal… shows both, and `roadie:obs-state` sends the loader's as
  `loaderVersion` (`pluginVersion` stays the connector's, the number updates and features key on).
- **`obs-request`**: any obs-websocket request, run inside this OBS through obs-websocket's plugin
  API, so a new OBS feature in Roadie needs no new connector (t4c0, 2026-11-08). No network and no
  WebSocket password: the call never touches obs-websocket's server. Everything is allowed except a
  block list: profiles, scene-collection switches, the stream service's settings and key, the canvas
  size, writing files at a named path, and other plugins' vendor requests. The list is sent as
  `obsRequestBlocked`.
- **`scripts/release.mjs`**: `prepare` builds, signs and stages a release; `publish` tags it and
  creates the GitHub release. Roadie reads the newest release from GitHub, so a connector release
  needs no Roadie deploy.

For roadie `docs/specs/stage-attach-to-obs-source.md` (Attach Stage sources to OBS sources):

- **`get-layout`**: every source's rectangle on OBS's canvas in any scene, on air or not, including
  sources inside groups and nested scenes, and sources whose eye is off (t4c0, 2026-11-07).
- **`roadie:obs-layout`**: the layout of the scene on air, sent to the dock only when it changes, and
  straight to Roadie's Stage pages in the same OBS through obs-browser.
- The Roadie Stage browser source is marked in the layout, never by its URL.

Tested: both DLLs build against OBS 30.0.0 with no warnings and pass the loader check against 30.0.0
and 32.0.4. **Not tested in OBS yet.**

## 1.0.0 — one-click updates, with crash rollback

Tag `v1.0.0`. Package: [releases/v1.0.0](releases/v1.0.0/README.md). **Install is now two files**;
see [Install on Windows](README.md#install-on-windows).

- **One-click updates.** The plugin is now a loader (what OBS loads, libobs only) and a core (the
  plugin itself). The dock's **Update** button downloads a signed core from this repo's GitHub
  release, verifies its ECDSA P-256 signature and SHA-256, and runs it from the next OBS start.
  This is the plugin's only outbound request, and only when the streamer presses Update.
- **Crash rollback.** A core that never reaches two minutes (or a clean close) on two starts in a
  row is marked bad, and the last good core runs instead. `revert-plugin` asks for the last good
  core on demand.
- **Take an OBS screenshot without Firebot** (first built as 0.3.4, which was never released): the
  `take-screenshot` command, answered only by an OBS that is streaming.
- `obs-state` reports the core's update state; `scripts/sign-core.mjs` signs a release.

Tested: the loader's rules on headless libobs (14 cases: fresh install, update, a core that crashes
OBS on start twice, one that crashes later twice, a bad core named again, a missing core); the
signature check against the release key; both DLLs build against OBS 30.0.0 with no warnings and
pass the loader check against 30.0.0 and 32.0.4. **Tested in OBS by t4c0 on 2026-11-04: it works.**
An update to a later release, and a rollback, can first be tried once that release exists. The macOS build is Roadie to-do #294.

See the [README](README.md#100-one-click-updates) for the install layout and update design.

## 0.3.3 — the first macOS build, and no crash when quitting OBS on a Mac

Tag `v0.3.3-test.1`. Adds the macOS (Apple Silicon) build contributed by **CtrlGremlin**, with a
fix for three crashes CtrlGremlin found in macOS crash reports when quitting OBS with the dock open:

1. The 100 ms audio publish kept calling into the dock page during shutdown and while OBS's quit
   dialog was open, after CEF had already dropped the page's main frame.
2. Resuming those calls after a fixed delay was unsafe while the quit dialog stayed open.
3. With the dock floating, Cmd+Q closes the dock's window before OBS's scripting-shutdown event, so
   the later browser close touched a freed view.

On macOS the plugin now stops calling into the page once OBS starts closing, under any modal dialog
(including native alerts) and inside nested event loops, resumes only when a quit is cancelled, and
closes its pages on Quit while every window still exists (unless an output is running, when OBS asks
first and the normal shutdown runs).

**Windows is unchanged** apart from the version: it already closes the pages at scripting shutdown,
before OBS removes the dock (see [docs/2026-09-30-shutdown-crash.md](docs/2026-09-30-shutdown-crash.md)).
Pausing under every dialog there would drop scene events and command results for no gain.

Verified: the Windows build and DLL-loader probes, and that CtrlGremlin's patches apply to 0.3.1's
source. Not verified here: the Mac build itself, the quit crashes being gone, and the dock on a Mac.

The published Mac package is a separate release, `macos-v0.3.1-test.1`.

## 0.3.2 — the sign-in survives a restart on OBS 33

On OBS 33 the dock asked for a sign-in at every start. OBS 33's browser moved to CEF's Chrome
runtime, which keeps cookies only for a store whose folder sits **directly** in obs-browser's config
folder; a deeper folder is silently treated as incognito (upstream obs-browser `bb9b32e`). The
plugin's store was `roadie-signal/browser-cookies`, one level too deep.

- The store is now **`roadie-signal-cookies`**, a direct child, on every OBS version.
- On the first start without it, the plugin copies the old store across (into a `.copying` folder,
  then renamed into place, so a failed copy leaves nothing half-made). An existing sign-in on OBS
  30–32 carries over. The old folder is left alone, so an older build still finds its sign-in.
- The log says `sign-in moved to the roadie-signal-cookies store` once, or that the copy failed and
  one more sign-in is needed. No paths or cookies are logged.

Verified: the build and DLL-loader probes. Not verified here: a sign-in surviving an OBS 33 restart,
and the carried-over sign-in on OBS 32.

## 0.3.1 — OBS's source numbers, for the Firebot import

A Firebot effect often names an OBS source by its number in a scene alone. Roadie's Firebot import
finds the name from the plugin, so a channel needs no Firebot connector for it (roadie
`docs/specs/obs-plugin.md` §20). `obs-state`'s `sources` gain `items` (scene item ids) and
`durationMs` (media length).

## 0.3.0 — every Roadie OBS action

Roadie's automation can set a text source, show or hide a source, mute or unmute an input, and turn
a filter on or off through the plugin, so a channel needs no bot connected to OBS for them (roadie
`docs/specs/obs-plugin.md` §19). Long commands arrive in acknowledged parts. `obs-state` gains
`sources` and `filters`. The **Tools → Roadie Signal…** choice is now labelled **Accept OBS changes
from**; it governs every command. The saved setting (`acceptFrom`) is unchanged.

## 0.2.0

The first release without a test suffix. Same source as 0.1.12.

## 0.1.12 — one settings window

- The Tools menu has one Roadie entry, **Roadie Signal…**, showing the plugin, OBS and Qt versions,
  browser and dock status, and holding the microphone and server choices.
- At startup the plugin lists every other loaded OBS module whose description starts with "Roadie
  Signal" or whose file name contains `roadie-signal`, logs each path, and warns naming the files to
  delete. Plugins before 0.1.12 do not check.
- **One dock for every server.** The **Roadie Signal** dock shows production's page, or staging's
  when staging is the only server. With both on, the staging page runs out of sight behind it
  (`QStackedLayout::StackAll`, so its browser keeps loading and sending).
- **One cookie store for every page.** Roadie's session cookie is per site, so the servers never see
  each other's; the shared Twitch login lets the hidden page sign in without a click.
- **The hidden page signs itself in.** Every five seconds, at most one attempt a minute, a trusted
  `/dock` page showing Roadie's sign-in screen follows its own Twitch login link. If Twitch wants a
  click, the settings window offers **Show the Staging sign-in**.
- **The plugin menu is the consent:** `obs-state` carries `share: true`.

## 0.1.11 — choose Production, Staging or both

**Send OBS data to** and **Accept scene changes from**, each Production, Staging, or both, both
defaulting to Production. Saved in the plugin's `settings.json` (`sendTo`, `acceptFrom`: 1
production, 2 staging, 3 both) and applied at once. Each server has its own trusted origin, sign-in,
session id and sequences; staging's page is `https://staging.roadie.gg/dock`. A server outside
**Accept** is answered `commands-off`, and its `obs-state` has empty `capabilities`.

## 0.1.10

A version label over 0.1.9 only.

## 0.1.9 — scene switching from Roadie

`obs-state` gains `scenes` and `capabilities`; the page can ask the plugin to switch scene through
the `document.title` command channel, answered by `roadie:obs-command-result`.

## 0.1.8 — version, stream health and crash reports

`obs-state` gains `pluginVersion` and `obsVersion`; new `roadie:obs-health` and `roadie:obs-crash`
events. All additive, so 0.1.8 is safe against an older hosted web app.

## 0.1.7 — shutdown fix and Stage transition events

Calls the public `closeBrowser()` while the dock tree is still alive, then destroys the widgets
normally, fixing the shutdown crash (see [tests/browser-probe](tests/browser-probe/README.md)).
Adds local Stage transition events. Streaming/recording/scene status now publishes from frontend
callbacks; the timer is only a five-second heartbeat. Roadie's matching web change adds a persistent
30-day dock login and cached Stage views.

## 0.1.6 — withdrawn

The first 0.1.6 candidate is **withdrawn; do not install or publish it**. Research reproduced an
access violation with OBS 32.0.4's real browser library when a queued paint ran during parent-dock
destruction. Its DLL and ZIP were removed from the tree.

## 0.1.5

Attempts to remove the browser dock before OBS clears scene/UI data during shutdown, and flushes
the dock's cookie store periodically and before browser destruction. A host screenshot confirmed it
loaded on OBS 32.0.4 / Qt 6.8.3, but it still crashed on close in the browser destructor (see
[docs/2026-09-30-shutdown-crash.md](docs/2026-09-30-shutdown-crash.md)).

Sign-in persistence needed a separate web-side fix: Roadie issued a session-only cookie, and OBS
32.0.4 ignores the cookie-manager persistence flag.

## 0.1.4

Adds a second local bridge for OBS streaming, recording and current-scene state, published within
one second plus a five-second heartbeat, with an opt-in in the page's Signal gear. Fixes a startup
failure on OBS 32.0.4: the QCef cookie API requires a relative storage name, not an absolute Windows
path (see [docs/cookie-directory-startup.md](docs/cookie-directory-startup.md)). Shows the running
version at the top of the Tools window, even if dock startup fails. Its shutdown crash was
reproduced on OBS 32.0.4.

## 0.1.0 – 0.1.3

Historical test builds:
[v0.1.3-test.1](https://github.com/m1st3r-t4c0/roadie-obs-connector/releases/tag/v0.1.3-test.1),
[v0.1.2-test.1](https://github.com/m1st3r-t4c0/roadie-obs-connector/releases/tag/v0.1.2-test.1),
[v0.1.1-test.1](https://github.com/m1st3r-t4c0/roadie-obs-connector/releases/tag/v0.1.1-test.1).
0.1.1 contains the cookie-path bug. The v0.1.0-test.1 DLL was tied to OBS 32.2.1 / Qt 6.11.1 and
cannot load on 32.0.4 (Windows error 127).
