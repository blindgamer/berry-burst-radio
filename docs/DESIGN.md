# Berry Burst Radio — design

Berry Burst Radio plays live radio stations from all over the world (about 68,000 stations in 234
countries, from the free Radio Browser directory at radio-browser.info, plus about 20,000 more in the
app's own list: iHeartRadio stations the directory lacks, NOAA Weather Radio broadcasts, stations made
only for the internet, and stations added by hand such as college football radio networks) without
going through any other streaming service, and can make any station sound like a real radio: a 1930s
cathedral set, a pocket transistor, a 1970s clock radio, a NOAA weather radio, a police scanner, a car
radio, a boombox, an HD Radio, shortwave, and more.

Two native versions are built at the same time from one shared C++ core:

* **Mac** — AppKit (Objective-C++), AudioToolbox decoding (MP3, AAC), AudioUnit output, libcurl for https.
* **Windows** — Win32 (C++), Media Foundation decoding (MP3, AAC), WASAPI output, WinHTTP for https.
  Runs on Windows 10 and 11 (x64), single .exe, no installer, no runtime to install.
* Ogg Vorbis is decoded on both by the core's own decoder (`core/ogg_vorbis.*`), the same code everywhere:
  not every Windows PC has a Vorbis decoder.

Accessibility comes first: every control is a native control with a spoken name, everything
works from the keyboard, status changes are announced to the screen reader (VoiceOver/TurnOver
on Mac; NVDA, JAWS and Narrator on Windows). It must also look calm and organized: a categorized
sidebar, one page at a time, generous spacing, few controls per row.

## Folder layout

```
core/        shared C++17, no platform headers
  common.*      strings, time, logging, files, WorkerPool, StereoRing
  json.*        small JSON parser/writer
  http.*        redirects + URL helpers; http_plain.cpp = socket HTTP (http://, accepts ICY)
  station.*     Station record
  directory.*   Radio Browser client, merged with the app's own list
  catalog.*     the app's own station list (station_catalog_data.cpp, made by tools/build_station_catalog.py)
  stream.*      playlists (.pls/.m3u/.asx/.xspf), ICY metadata, HLS (+ MPEG-TS demux)
  decoder.h     the Decoder interface; createDecoder() sends Ogg Vorbis to ogg_vorbis, MP3/AAC to the platform
  ogg_vorbis.*  Ogg pages, the Vorbis decoder, Ogg song titles, Ogg recording (headers first)
  ogg_test_clip.cpp  1.3 s of a NOAA weather stream in Ogg Vorbis (public domain), for the self-test
  resampler.*   windowed-sinc resampler with drift correction
  radio_dsp.*   radio sound engine + profiles.cpp (the radio catalog)
  player.*      connection thread, decoder, buffer, DSP, reconnect / follow moved stations
  library.*     favorites, recents, settings (library.json)
  app_core.*    commands shared by both UIs, announcements, pages, key table, help text
  selftest.*    headless checks used by the Mac CLI and "Berry Burst Radio.exe --selftest"
mac/         AppKit app + platform_mac.mm (libcurl https, AudioToolbox decoder, AudioUnit output)
win/         Win32 app + platform_win.cpp (WinHTTP https, MF decoder, WASAPI output), .rc, manifest
tools/       wdcli.cpp (Mac command-line test of the whole core), dsp_demo.cpp (renders profile WAVs),
             build_station_catalog.py (gathers and tests the app's own station list),
             added_stations.json (stations added by hand)
docs/        this file
```

Build (on this Mac): `make mac` (build/mac/Berry Burst Radio.app), `make mac-zip` (the portable Mac zip: one
app for Apple Silicon and Intel Macs, with Read Me.txt and Self-test.command), `make win` (build/win/Berry Burst
Radio.exe, cross-compiled with Homebrew mingw-w64, statically linked), `make cli`, `make dspdemo`.

## Threads

* UI thread: all UI, Library, AppCore commands. A UI timer calls `AppCore::tick()` ~4×/s and
  refreshes the player display from `Player::status()`.
* WorkerPool (3 threads): directory searches, favicons, favorites check. Results come back on the
  UI thread through the poster (Mac: dispatch_async main queue; Windows: PostMessage to the main
  window with a queued std::function).
* Player connection thread: HTTP/HLS reading, ICY parsing, decoding, resampling, writing the ring.
* Audio thread (device callback): reads the ring, runs RadioDsp, volume, meters. Never blocks.

## Keys (same on both; Command on Mac = Ctrl on Windows)

| Command | Mac | Windows |
|---|---|---|
| Now Playing | ⌘1 | Ctrl+1 |
| Favorites | ⌘2 | Ctrl+2 |
| Recently Played | ⌘3 | Ctrl+3 |
| Radio Sound | ⌘4 | Ctrl+4 |
| Popular Worldwide | ⌘5 | Ctrl+5 |
| Near Me | ⌘6 | Ctrl+6 |
| HD Radio | ⌘7 | Ctrl+7 |
| Countries | ⌘8 | Ctrl+8 |
| Genres | ⌘9 | Ctrl+9 |
| Search for stations | ⌘F | Ctrl+F |
| Settings | ⌘, | Ctrl+, |
| Play / Pause | ⌘P | Ctrl+P |
| Stop | ⌘. | Ctrl+. |
| Previous favorite | ⌘[ | Ctrl+[ |
| Next favorite | ⌘] | Ctrl+] |
| Volume up / down | ⌘↑ / ⌘↓ | Ctrl+Up / Ctrl+Down |
| Mute | ⌘0 | Ctrl+0 |
| Add to / remove from favorites | ⌘D | Ctrl+D |
| Record / stop recording | ⌘R | Ctrl+R |
| Add station by address… | ⌘N | Ctrl+N |
| What's playing (spoken) | ⌘I | Ctrl+I |
| Original sound on/off | ⌘B | Ctrl+B |
| Help | ⌘? | F1 |
| Move between sidebar, page and player bar | (VoiceOver) | F6 / Shift+F6 |

Media keys (play/pause, stop, next, previous) also work. In lists: Return plays, Delete removes
a favorite. No list of keys on the main screen: keys show in the menus and in Help.

## Window

```
┌──────────────┬───────────────────────────────────────────────┐
│ LISTEN       │  Page title                                    │
│  Now Playing │  subtitle                                      │
│  Favorites   │                                                │
│  Recently    │  page content                                  │
│ DISCOVER     │                                                │
│  Search      │                                                │
│  Popular     │                                                │
│  Trending    │                                                │
│  Near Me     │                                                │
│  HD Radio    │                                                │
│  Internet    │                                                │
│  Countries   │                                                │
│  Genres      │                                                │
│  Languages   │                                                │
│ SOUND        ├───────────────────────────────────────────────┤
│  Radio Sound │ ⏮ ▶ ⏹ ⏭  Station / song …   ♡   Volume ──●──   │  ← player bar (hidden on
│ APP          │                                                │    the Now Playing page)
│  Settings    │                                                │
└──────────────┴───────────────────────────────────────────────┘
```

Pages (`pages()` in app_core): `now`, `favorites`, `recent`, `search`, `popular`, `trending`,
`near`, `hd`, `internet`, `countries`, `genres`, `languages`, `sound`, `settings`. Sidebar groups: Listen,
Discover, Sound, App. Menus: (app menu on Mac) · Edit · Playback · Station · Sound · Go · Window
(Mac) · Help. Every page reachable from the Go menu; every command in a menu with its key.

### Now Playing (`now`) — the main screen
* Station card: logo (favicon, 96 px, rounded; radio icon if none), station name (large),
  "Now playing: song" line, "location · genre" line, "quality" line, status sentence.
* Transport row: Previous, Play/Pause (one button whose title changes), Stop, Next,
  Add to Favorites / Remove from Favorites.
* Record (title flips to Stop Recording) and a status line beside it: what is being recorded, for how
  long and how big, or where the last recording was saved.
* Volume slider (0–100, named "Volume") and Mute toggle.
* Radio sound: Type of radio → Brand → Model. Mac: three pop-up menus. Windows: three lists side by
  side (standard list views, as the first release's radio lists were). Choosing in any of them
  switches the sound at once. Then the "Original Sound" check box, Signal strength, and the radio's
  description.
* Signal meter (simulated reception, 0–5) and level meter.
* When stopped, a resume card at the top: "Pick up where you left off" + button
  "Resume <station>" + buttons "Favorites" and "Search". First run (nothing played yet):
  "Welcome to Berry Burst Radio. Choose a station to start." + "Popular Worldwide", "Near Me", "Search".
* Startup setting: show this page with the Resume button (default), or resume automatically.

### Station lists (`favorites`, `recent`, `search`, `popular`, `trending`, `near`, `hd`, `internet`, `countries`, `genres`, `languages`)
* Title + subtitle (what the list is, number of stations).
* Table with columns Name · Location · Genre · Quality (Favorites: Name · Location · Genre · Note).
  Return or double-click plays. Context menu: Play, Add/Remove favorite, Details, Copy stream
  address, Open station website.
* Buttons under the table: Play · Add to Favorites (title flips to Remove from Favorites) ·
  Details… ; Favorites adds Move Up · Move Down · Rename… · Remove · Add Station by Address… ;
  Recently Played adds Clear History. "Show More" when a directory list may continue (offset paging).
* Loading / empty / error states are text in the subtitle, plus "Try Again" on error.
* Search: "Station name" field + Search button; filters Country, State/Region (filled when the
  country has states), Genre (top tags), Language; "Only HD Radio stations" check box; Sort
  (Most popular, Trending, Most votes, Name, Recently updated, Best quality).
* Popular Worldwide: order Popular. Trending: order Trending. Near Me: Country + State popups,
  default = home country/state from Settings. HD Radio: stations whose name/tags show HD1–HD4
  (mostly US; their HD2/HD3 sub-channels are streamed online), with a State popup for the US.
* Countries / Genres / Languages: a facet list on the left (name + station count, with a
  "Filter" text field above it), the stations of the selected entry on the right. Countries:
  a State/Region popup above the stations when the country has states (United States!).
* Internet Radio: the same facet layout, from the app's own list only (no network): "All Internet
  Radio" first, then the genres of the internet-only stations with their counts. Stations with the most
  listeners first, then A to Z. Mixed lists (Search, Genres…) leave out internet stations Radio Browser
  also lists; this page shows them all.

### Radio Sound (`sound`)
* Type of radio → Brand → Model (as on Now Playing: pop-up menus on Mac, three lists on Windows) →
  description + "Plays: AM, mono" line. Choosing applies it at once, so arrowing through previews
  each radio live.
* Original Sound check box (⌘B / Ctrl+B).
* Knobs (sliders, -100..100 unless noted, named for screen readers):
  Reception (Weak … Strong, 0..100), Tone (Dark … Bright), Bass, Static (Less … More),
  Drive (Clean … Overdriven), Room popup, Battery popup (Fresh / Low / Nearly dead; enabled only
  for battery radios). "Reset to Factory Sound" button. Knobs are remembered per radio.

### Settings (`settings`)
* Starting up: "When Berry Burst Radio opens" popup: Show Now Playing with a Resume button / Resume
  the last station automatically.
* Announcements: Announce song and show titles; Announce connection changes.
* Playback: Buffer (Short 1.5 s, Normal 3 s, Long 8 s, Very long 15 s); Tuning sounds between
  stations; Reconnect automatically and follow stations that move or are taken over; Check
  favorites for moved stations when Berry Burst Radio opens.
* Recording: Record popup (What you hear, with the radio sound / The station without the radio sound /
  The station's stream exactly as sent, MP3, AAC or Ogg, nothing converted); Format popup (AAC in an .m4a
  file / FLAC / WAV); AAC quality (96, 128, 160, 192 kbps); Save recordings in (default: the Berry Burst
  Radio folder in Music) + Choose Folder… + Open Recordings Folder; "When I change stations, go on
  recording the new station in a new file"; "Split recordings by song" (off until checked); a short help
  text.
* Where you are: Country popup, State/Region popup (for Near Me), Mains power hum
  (Automatic / 60 Hz / 50 Hz).
* Station lists: Hide stations that fail the directory's checks; Only show stations Berry Burst Radio
  can play; Scan internet-only stations once a day (on by default); Scan Internet Streams Now; a status
  line (how many internet-only stations, when the last scan was and what it did, or how this one is
  going).
* Windows only — Appearance: Theme (Follow Windows / Light / Dark). Mac follows the system.
* Footer: "Station directory: radio-browser.info (server …)".

### Dialogs
* Station Details: read-only multi-line text (name, location, language, genre, quality, homepage,
  stream address, votes, last checked, directory id) + Play, Add to Favorites, Open Website,
  Copy Stream Address, Close.
* Rename Favorite: one text field, OK / Cancel.
* Add Station by Address: Stream address field, Name (optional), "Play it now" check box, a status
  line, Add Station / Cancel. Add Station connects for a moment and decodes a second of sound first;
  if that fails it says why, and pressing Add Station again with the same address adds it anyway.
  The station goes to Favorites.
* Help: read-only text window with `helpText()`.

## Look

* Fonts: system UI font (Mac: SF; Windows: Segoe UI Variable, else Segoe UI). Sizes: page title
  20–22 pt semibold, station name on Now Playing 26 pt semibold, body 13 pt (Mac) / 10 pt
  (Windows), secondary text in the secondary label colour.
* Spacing: 8 / 12 / 16 / 24 px grid; 24 px page margins; rows of controls aligned to one left edge.
* Accent: blue #2F6FED (light) / #6EA8FE (dark). Mac uses system colours + accent.
* Windows palette — Light: window #F6F7FB, sidebar #ECEFF5, card #FFFFFF, text #1B1D22,
  secondary #5B6270, accent #2F6FED. Dark: window #1C1D21, sidebar #16171A, card #25272C,
  text #ECEDEF, secondary #A3A9B5, accent #6EA8FE. High Contrast on: system colours only,
  no custom painting.
* Per-monitor DPI aware (Windows manifest), everything scaled by DPI.

## Accessibility rules (both versions)

* Native controls only (no custom-drawn buttons that lose their role). Every control has a name:
  buttons by their title; fields, popups and sliders by a label (Mac: accessibilityLabel;
  Windows: a static label just before the control in tab order, plus
  IAccPropServices::SetHwndPropStr(PROPID_ACC_NAME)).
* Windows: standard controls only, never owner-drawn (no CBS_/LBS_/BS_OWNERDRAW, no WM_DRAWITEM).
* Windows: Type of radio, Brand and Model are lists (list views), never combo boxes. In December
  2026 the radio choice as combo boxes, owner-drawn and then standard, was not read by testers'
  screen readers, while the first release's radio lists were; the user requires lists.
* Every Windows build runs `tools/check_win_accessibility.py` first. It stops the build on an
  owner-drawn control, a control with no name, one that is not a Tab stop, or a radio choice that is
  not a list.
* Logical tab order: sidebar → page (top to bottom) → player bar. Windows: F6 cycles the three.
* Mac: Tab and Shift-Tab reach every control whatever the Keyboard navigation setting in System
  Settings (with it off, which is the default, AppKit leaves buttons, menus and sliders out of Tab).
  Controls come from the ui_common factories (WDButton, WDCheckbox, WDPopup, WDSlider), whose
  classes take the focus; `WDInstallTabNavigation()` makes every window move the focus with a Tab
  no control used (AppKit's window ignored it) and gives every NSAlert focusable buttons.
  Pop-up menus work like Windows combo boxes: arrows, Home, End, Page Up/Down and typed letters
  choose at once; Space or Option-Down opens the list.
* Checks before every install or tester zip: the Mac smoke test (`WD_SMOKE_TEST=1`) presses real
  Tab and Shift-Tab on every page and in a dialog and must report "Tab and Shift-Tab reach all N
  controls" everywhere, and works the radio menus with the keys; `WD_AX_TEST=<page>` shows one page
  without taking the keyboard, for checks from outside through the accessibility interface.
* Announcements through the screen reader: Mac `NSAccessibilityAnnouncementRequestedNotification`
  (high priority); Windows `UiaRaiseNotificationEvent` (loaded dynamically, Windows 10 1709+).
  What is announced comes from `AppCore::tick()` (titles and connection changes, per Settings).
* Never move focus by itself, except: after a page switch focus goes to the page's first useful
  control (search field, list).
* Tables: the selected row speaks name, location, genre and quality.

## Where the stations come from

Two sources, searched together by `Directory`:

* **Radio Browser** (radio-browser.info), the free, open directory: about 68,000 stations, queried live.
* **The app's own list** (`core/catalog.*`, data in `core/station_catalog_data.cpp`): stations Radio
  Browser doesn't have, built into the app. Uuids start with `bbr-`, so the app never sends them to
  Radio Browser (click counts, lookups). `tools/build_station_catalog.py --fetch --check` rebuilds it:
  * iHeartRadio's public station list, read state by state (the per-state lists are complete; paging
    the whole list skips stations), plus Mexico and the Canadian, Australian and New Zealand lists:
    names like "WiLD 94.1 (WLLD, Tampa)", call letters, frequency, city and state as search words,
    genres mapped to the directory's tags, HD2–HD4 channels tagged "hd radio".
  * NOAA Weather Radio: the live streams listed at wxradio.us ("NOAA Weather Radio KEC94, Phoenix,
    162.550 MHz"), tagged "weather radio". WXRadio's terms: the streams are for direct listening by end
    users; relaying or harvesting them is not allowed and heavy use gets an address blocked. The app
    only ever plays the stream the listener chose, and the builder tests these one at a time.
  * More NOAA Weather Radio streams, from volunteers' weather radios (`--fetch-weather`):
    - GWES WeatherRadio (weatherradio.org): its open API (icestats.weatherradio.org, the live streams),
      offered for building on. Its transmitter list (transmitters.weatherradio.org) names every stream:
      town, state, frequency, Spanish or marine, and the counties it covers (search words).
    - weatherUSA (weatherusa.net/radio, api.weatherusa.net/v1/wxradio): its own streams, its relays of
      volunteers' home servers (reached only through the relay, so a home connection isn't loaded) and
      the volunteers' streams it links to. Its terms: personal, non-commercial use that doesn't burden its
      network. The app plays only the stream the listener picks; the builder tests one at a time.
    - Volunteers' own Icecast servers (Bemidji Weather, WXStream, Hersey Weather, Roller Network…): their
      public status-json.xsl lists every stream; only streams named with an NWR call sign are taken.
    - Weather streams in the Icecast directory and on broadcast-weather.net's list.
    - Left out: WXRadio streams found elsewhere (WXRadio's own list has them), transmitters marked out of
      service, Ogg Opus and FLAC streams (Ogg Vorbis is taken), and Broadcastify (its feeds are only for
      licensed apps; no consumer apps).
    One entry per stream; a stream reached at several addresses (https and a port) is one entry with its
    addresses tried in order. A transmitter's other streams take its name (WXRadio's form of the town
    when it has one) and say whose they are: "NOAA Weather Radio KEC61, Mobile, 162.550 MHz (GWES
    stream)". Ids: WXRadio's "wx" + path, the others "wx-<server>-<path>" (stable across rebuilds).
    A WXRadio stream whose address gives no call sign takes the one transmitter of its town on its
    frequency ("NOAA Weather Radio WXM42, Hagerstown, 162.475 MHz (second stream)").
  * Backup streams (`WeatherBackups`, player.h): a weather stream's backups are the other streams of the
    same transmitter on the list, found by the call sign in the names (`weatherTransmitterOf`,
    `catalogTransmitterStreams`): the same broadcast, for the same area, never another transmitter's.
    When the stream playing stops answering (two tries, or one for a hard error), the player switches at
    once to the next backup, in turn, and says "<stream> isn't answering. Switching to a backup stream of
    the same transmitter: <backup>." (a `BackupStream` event). After a round with none answering it says
    "None of the N streams of this transmitter is answering. Still trying them." once, and goes round again
    with the usual longer waits. A stream with no backup never switches; it keeps reconnecting as any
    station does. Nothing about the stream chosen changes: it stays on the list (weather streams are never
    taken off), favorites and recents keep it, and Play (or choosing it again) starts with it, so it plays
    again once it's back. A stream from Radio Browser naming one call sign (and weather in its name or
    tags) gets the list's streams of that transmitter as its backups. 170 of the 251 streams have a
    backup (December 11, 2026).
    Radio Browser leaves one out only when it lists the same stream, not another stream of the transmitter.
  * Left out: every station Radio Browser already lists with a working stream, matched by stream
    address (host and path, iHeart zc number, StreamTheWorld mount…), by call letters in the same state
    or on the same frequency, or by the same name in the same state; Radio Browser stations with no
    country are matched by call letters and frequency.
  * Every stream is tested (playlists followed, the first audio bytes sniffed for MP3, AAC and Ogg, and
    an Ogg stream's first packet read to tell Vorbis from Opus); dead ones and formats the app can't play
    (Opus, FLAC) are dropped. Transmitters of one stream in one state become one entry ("K-LOVE (12
    stations in Ohio)").
  * Stations added by hand, from the user's playlists (December 18, 2026): `tools/added_stations.json`,
    with 84 college football radio networks, a few country, sports and Christmas stations (North Pole
    Radio from The Santa Tracker), and NOAA weather streams. Ids are `add-NAME`; weather streams get the
    usual weather ids and names. `--check-added` tests just these (and tests whose result is old). One
    that another list already has (the same stream, or the same call letters in the same state) isn't
    added twice; a weather list's entry for it is kept like a hand-added one. A hand-added station stays
    on the list even when it doesn't answer when tested (game-day networks are on the air around games);
    one that answers with sound the app can't play is left out.
  * Every entry has its own id (a station is kept in favorites by it) and its own name: two stations
    that would share one say which is which ("KMBZ-AM" and "KMBZ-FM", "second stream", "stream 2").
  * The data is one tab-separated text block with the common address beginnings shortened (`~0`…`~9`,
    the same table as `kPrefixes` in catalog.cpp).
* Merging: with no filter (Popular, Trending) only Radio Browser answers. Otherwise the list's matches
  are paged with the same offset and limit and interleaved with Radio Browser's page (A to Z for Name
  order); a list station whose stream address is on the Radio Browser page is dropped. "Show More"
  stays while either source may have more. Countries, states, genres and languages add the list's
  counts. A list station is looked up locally when a favorite is checked or reconnects, and a
  replacement for a vanished one is looked for in the list by name first.
* **Internet-only stations** (also in the app's own list, `tools/build_station_catalog.py
  --fetch-internet --check`): stations made for the internet, on no transmitter, from three public
  sources: laut.fm's API (api.laut.fm; stations with at least one listener), SomaFM's channel list
  (api.somafm.com/channels.json) and the Icecast directory (dir.xiph.org/yp.xml). Left out: names with
  call letters, a frequency, FM/AM/DAB, scanner, police, fire, aviation, rail and weather feeds, and
  encoders' default names. From the Icecast directory a station's MP3 and AAC streams are taken; a station
  heard there only in Ogg gets its Ogg streams, tested to tell Vorbis (played) from Opus (not played): of
  277 tested on December 18, 2026, 62 were Vorbis, 151 Opus and 42 FLAC. `--check-new` tests only streams
  never tested before. Ids are `lautfm-NAME`, `somafm-CHANNEL` and `icecast-<12 hex>` (FNV-1a of the
  station's name, so the same station at a new address keeps its id). A 14th field holds flags: `r` =
  Radio Browser lists it too (then only the Internet Radio page shows it). Ranked by listeners.
* **SHOUTcast's directory is left out** (checked December 18, 2026, when the user asked for it): its
  website's terms (September 19, 2024) forbid automated access and copying its directory into another app
  without written approval, and its API needs a developer ID whose license (January 9, 2018) forbids
  recording its stations and storing its directory, and asks for branding, samples and monthly reports.
  Stations that run on SHOUTcast's server software are in the app when Radio Browser lists them.
* **The scanner** (`core/stream_scanner.*`), on a thread of its own, once a day while the app is open
  (Settings) or with Scan Now; its changes are kept in `internet streams.json` in the app's data folder
  and laid over the built-in list (`catalog.cpp`, the overlay: added, moved, weather kept off, listener counts):
  * Nothing comes off the list for being down, however long (the user's rule, December 11, 2026: a stream
    that's down for days may come back). A station that isn't on the air stays; the scan's report counts
    them ("2 that weren't on the air this time stay on the list, in case they come back."). Stations an
    earlier version took off go back on the list when the app opens (`catalogRestoreRemoved`), and their
    favorites' "Stopped streaming" notes go. The only thing taken off is weather radio found among the
    internet streams (below): it has its own list.
  * laut.fm: the listener counts (one small download) show who is on the air. A station not there is
    looked up on its own: a new stream address → moved; gone or switched off → it stays. New stations with
    listeners are added (their details 50 at a time, at most 1000 a scan).
  * SomaFM: the channel list; new channels added, new playlist addresses moved; a missing one stays.
  * Icecast directory (its 9 MB list at most once a week; daily with Scan Now): a listed stream is on the
    air. For one no longer listed, the directory is searched for the same name at a new address, tried
    first (moved); with none, it stays. Up to 100 new streams a scan are added, each tried first.
  * Safety: requests one at a time with pauses; a source whose answer looks wrong (far too few stations)
    is skipped that time. Weather
    radio is never scanned or tried, nor put on the Internet Radio list (`offLimits`): its servers
    (wxradio, gwes-cdn, weatherusa, weatherradio), an /NWR/ folder, or an NWR call sign as the stream's
    name (KEC61, WNG672, WZ2531; those prefixes only, so "/wow64" is still a station). A weather stream
    found there before under another name ("HotwX") comes off the list quietly.
  * When an internet-only station stops while playing, the player asks its source at once
    (`relinkInternetStream`): a new address → it switches and says so. It never takes a station off the
    list: one that's down now may be back in a minute or in a few days, so it keeps reconnecting.
    Favorites follow a moved stream.
  * `wdcli inetlist` runs the offline checks (also part of the self-test); `wdcli inetscan DIR` runs one
    real scan with its files in DIR.
* The self-test checks the list: its size, unique ids and names, at least 100 Florida stations, WiLD 94.1 in
  Tampa, at least 50 weather streams, that Search returns it, and that WLLD's stream really decodes. It also
  decodes the Ogg Vorbis clip (`core/ogg_test_clip.cpp`) and checks it against what the Mac's own Ogg decoder
  makes of it, fed whole and a byte at a time, a recording started mid-stream, song titles, and that Opus is
  told apart.

## Player behaviour

1. Resolve the address: playlists (.pls/.m3u/.m3u8/.asx/.xspf, or by content type) → stream
   addresses, tried in order. HLS (`#EXTM3U` + `#EXT-X-…`) → master → best audio variant →
   media playlist, segments fetched in order (ADTS .aac, MPEG-TS .ts; fMP4 not yet).
2. Connect with `Icy-MetaData: 1`; strip ICY metadata, StreamTitle → now playing.
3. Codec from Content-Type (audio/mpeg → MP3; audio/aac, audio/aacp → AAC), else sniffed from
   the first bytes. Ogg: the first page's codec decides. Vorbis → the core's own decoder, with song
   titles from its comment header ("Artist - Title"); a new Vorbis header in the stream (a chained
   stream) starts the decoder over. Opus, FLAC, Speex → "This station uses the Opus format (in Ogg),
   which Berry Burst Radio can't play yet" and the like. Radio Browser labels Opus streams "OGG" too,
   so a station labeled OGG is listed only if its name and address don't say Opus.
   A recording of the stream as sent from an Ogg station is an .ogg file that starts with the stream's
   header pages, then whole pages, so one started mid-stream plays. An MP3 or AAC one starts on its first
   whole frame.
4. Decode → resample to the output rate (drift-corrected so the buffer stays near its target)
   → ring buffer (40 s) → audio thread: RadioDsp → volume → output.
5. Prebuffer = Settings buffer. Underrun → Buffering (tuning static if enabled), resumes by itself.
6. Lost connection → Reconnecting: retry the same address (1, 2, 4, 8 s). Still failing →
   look the station up again in the directory by its id: a new address → "moved" (switch, update
   favorites, announce "<station> moved to a new stream address"); a different name → it was
   taken over/renamed: switch to that connection and announce "<old> is now <new>"; entry gone →
   search by name and country for a replacement. A 301/308 permanent redirect also updates the
   stored address. Then keep retrying every 15–30 s until the user stops. A NOAA Weather Radio
   stream with a backup stream switches to it instead (see Backup streams above). Playing well
   means 15 seconds without a break since the last reconnect; only then does the retry count
   start over, so a stream that keeps cutting out counts as not answering.
7. At startup (setting on) all favorites are looked up in one directory request; moved or
   renamed ones are updated and noted ("Moved to a new stream address on 2026-12-11").
8. Split recordings by song (Settings, off until checked): each song in a file of its own, "01 Artist -
   Title.m4a" and on, in a folder named like an unsplit recording ("WiLD 94.1 (WLLD, Tampa) 2026-12-18
   23.05", the station's part at most 60 characters, a song's at most 80, so Windows paths stay under 260).
   A song's title (ICY StreamTitle, an HLS segment's ID3 tag, an Ogg comment header) comes with the bytes
   its song starts with, while up to a buffer's worth of sound is still waiting to be heard, so the split
   waits for that sound. Sound recordings (what you hear, the station's sound): the player counts the frames
   heard (`Session::heard`, emptied frames included) and gives the recording the song's start as "after N
   more frames" (the ring's fill when the title came); the recording's writing thread starts the next file
   on that exact frame. The stream as sent: the title marks the part of the stream it came with, and the
   split comes when that part is heard; MP3 and AAC files start on their first whole frame (two frame
   headers a frame apart, `firstFrameStart`), the song before getting the end of its last frame; an Ogg
   song's file starts with the first page of the song's own stream (Icecast sends each song as a new
   chained stream), or, if none begins within two parts, at the next page after the headers in effect.
   A file waits until its title has held 5 seconds of sound (at most 30): a title gone sooner (a quick
   jingle, a title the station corrects) goes with the song after it; a longer announcement with its own
   title gets its own file. The same title again (a reconnect) doesn't split; a file that has
   no sound yet when a song starts takes the song's name and number. The first file is named after the
   song heard when Record is pressed (a newer title may still be waiting in the buffer). With no song heard
   yet (Record pressed as the station comes on, or the next station's recording after a station change),
   the first file waits up to 15 seconds of sound for the station's first title, which names the song
   already playing (an ICY title comes after the stream's first metaint bytes); with none, it's named after
   the station. The length shown keeps counting while a file waits. When the
   connection drops and the buffer is emptied, a song that was waiting starts with the next sound.
   M4A and FLAC files are tagged with the artist and title ("Artist - Title"; without " - " all of it is
   the title, the station the artist). The setting is read when a recording starts.

## Radio sound catalog (core/profiles.cpp)

Chain: digital transmission (HD/DAB/satellite/Bluetooth/stream codec, dropouts, HD acquisition and
blend to analog FM) → far-end transmitter processing (CB, ham, two-way) → reception (band) → receiver
bandwidth → AGC (with hang on SSB rigs) → DSP noise reduction (modern ham rigs) → amplifier (tube /
transistor class-B with crossover distortion / IC; battery sag) + hum or vibrator buzz → speaker
(high-pass at its resonance with Q, high roll-off, peaks) → cabinet (resonances + short box
reflections) → room (small FDN reverb) → stereo width → loudness-matched output with a peak limiter
(instant attack, 40 ms release).
Reception lower = more static, fading, stereo→mono blend, multipath, squelch bursts, digital dropouts
or blend to analog, depending on band. Mains hum (50/60 Hz + harmonics) only on mains-powered sets.

Fading follows real propagation, not a volume knob:
* The signal's strength is Rician fading made by a sum of sinusoids (Jakes' model, `Fading` in
  dsp_blocks.h): a steady wave plus scattered waves drifting in and out of step, so the level moves
  smoothly and at random, with brief deep fades and broad peaks. The ratio of steady to scattered power
  comes from the reception knob alone (how far the signal travels), not from the radio's sensitivity:
  about 22 dB at a strong setting on AM (steady within a dB), falling to near Rayleigh fading when
  barely there. Shortwave always fades a little (14 dB down to Rayleigh, faster); longwave hardly at
  all; CB "skip" fades quickly. A profile's fadeAmt scales the swing.
* Carrier AGC: the receiver follows the carrier, so through a fade it holds the station near its
  level and brings the static, crackle and whistles up with it (at most +14 dB), and the station sinks
  into the noise and climbs back out. Its range (14–40 dB) and how closely it holds (60–90 % of the fade
  in dB) come from the radio's AGC amount; it pulls the gain down in 20 ms and lets it up over 250 ms.
  A crystal set has none: the station itself swells and fades.
* FM, weather, scanner and two-way FM: the signal drifts by a few dB, more when weak, which moves
  the hiss, the stereo blend, the noise clicks and the squelch with it. Near the FM threshold the noise
  captures the detector: the station drops back under the hiss in bursts.
* Squelch (scanner, two-way, weather, CB): it closes at random only when a weak signal fades; the
  "end of transmission" closures a scanner, walkie-talkie or CB makes on a good signal come only in a
  pause of the program (60 ms level 15 dB under its 2.5 s average), with the squelch's noise burst, and
  it opens again when the program comes back, so it never cuts into a word.
* HD Radio, DAB and satellite: the same drift decides when a weak signal drops out or blends to
  analog, so the dropouts come in the fades.
* Shortwave: the carrier fades on its own with the same motion (envelope-detector distortion), and
  the selective-fading comb's second path swings through zero smoothly rather than flipping.
No emergency alert tones, SAME bursts or 1050 Hz attention tones are ever generated, not even on
weather radios; transceivers never beep and SSB is never pitch-shifted.

Changing radio cross-fades over 50 ms between two chains. A digital radio (HD, DAB, satellite, Bluetooth,
streaming gadgets) needs about 21 ms before its codec sounds, so its fade-in starts then; turning bypass
off waits for it the same way. Bypass and the original are bit-exact.

Bands: Direct (the stream itself, through a network model), AM, FM (stereo), FM mono, HD, DAB,
Weather (NOAA narrowband FM with squelch), Shortwave (selective fading; envelope-detector distortion
when the carrier fades unless the radio has a synchronous detector), Longwave, Satellite, Scanner,
SSB (product detector: flat fading, no carrier whistles, hang AGC), CB (AM with a noise limiter,
squelch and channel-change bursts), Two-way FM (narrowband FM with squelch and picket-fencing).

HD Radio: after `reset()` (a new station) an HD radio plays the analog FM signal and blends to digital
when it locks, a few seconds later (per radio: lock time, blend speed, how long it holds the digital
signal as reception weakens). Analog and digital are not perfectly time-aligned: each station gets a
random slip up to the radio's limit, heard as a jump during the blend. `DspSettings::hdChannel` 2..8
(HD2..HD8 sub-channels) has no analog program: silence until the lock, a brief stutter then mutes
when the signal goes, and the sub-channel's lower bitrate. Switching radios while a station plays
starts the new radio already locked.

| id | Name | Era | Band | Stereo | Battery | Room | Character |
|---|---|---|---|---|---|---|---|
| **original** | **Original Sound** | | | | | | The stream exactly as the station sends it. |
| original | Original Stream | — | Direct | yes | no | None | no processing |
| **vintage** | **Crystal and Tube Radios** | | | | | | Crystal sets and tube radios from the 1920s to the 1950s. |
| crystal-set-1922 | Crystal Set with Headphones | 1922 | AM | no | no | None | no amplifier, high-impedance phones 400–2800 Hz, faint, static, diode distortion |
| atwater-kent-55 | Atwater Kent Model 55 | 1929 | AM | no | no | LivingRoom | its early speaker has a pinched, horn-like midrange and light bass, and stations swell and fade more than on later sets; 60–5000 Hz |
| philco-90 | Philco 90 Cathedral | 1931 | AM | no | no | LivingRoom | deeper and rounder than most cathedral sets, with a warm, woody low end and soft treble; 50–4000 Hz |
| cathedral-1932 | Cathedral Table Radio | 1932 | AM | no | no | LivingRoom | 6" field-coil speaker, arched wood cabinet, 80–3500 Hz, boxy 250 Hz, hum 60/120, tube warmth, slow AGC |
| console-1938 | Floor Console Radio | 1938 | AM | no | no | LivingRoom | 12" speaker, big cabinet, bass ~60 Hz, 110 Hz boom, 4.5 kHz, rich tubes |
| emerson-catalin | Emerson Catalin Tabletop Radio | 1940s | AM | no | no | Bedroom | small, bright and boxy, with AC/DC hum and a hard ring from the plastic cabinet; 170–3300 Hz |
| rca-victor-tabletop | RCA Victor Tabletop Radio | 1940s | AM | no | no | LivingRoom | mellower than the plastic sets, with soft highs and a warm midrange made for the evening news and the big bands; 120–3000 Hz |
| bakelite-1948 | Bakelite "All American Five" Table Radio | 1948 | AM | no | no | Kitchen | 4" speaker, 180–3000 Hz, honky 900 Hz, AC/DC hum and buzz, breaks up when loud |
| tube-portable-1950 | Tube Portable | 1950 | AM | no | yes | None | 4" speaker, leatherette case, 3.2 kHz, low headroom |
| grundig-majestic | Grundig Majestic Radio with FM | 1950s | FM mono | no | no | LivingRoom | extra treble speakers give FM a broad, sparkling sound that American table radios of the time didn't have; 40–12000 Hz |
| tube-fm-1956 | AM/FM Tube Table Radio | 1956 | FM mono | no | no | LivingRoom | 6×9 oval in walnut, 90–9000 Hz, warm, light hum |
| **transistor** | **Pocket and Transistor Radios** | | | | | | Pocket and transistor radios, from the first one in 1954 to today. |
| regency-tr1 | Regency TR-1 | 1954 | AM | no | yes | None | four transistors and a tiny speaker make it thin, strained and hissy, and it breaks up when pushed; 400–2600 Hz |
| pocket-1957 | 6-Transistor Pocket Radio | 1957 | AM | no | yes | None | 2¼" speaker (fs 450 Hz), 450–3200 Hz, crossover distortion, harsh when loud |
| sony-tr610 | Sony TR-610 | 1958 | AM | no | yes | None | crisper and cleaner than the early American sets, with a bright little speaker that favors voices; 300–3400 Hz |
| zenith-royal-500 | Zenith Royal 500 | 1950s–60s | AM | no | yes | None | it pulls stations in cleanly and sounds fuller and less shrill than most pocket sets of its day; 220–3800 Hz |
| earphone-1961 | Transistor with Single Earphone | 1961 | AM | no | yes | None | magnetic earpiece 600–3000 Hz, close and thin |
| ge-pocket-am | GE Pocket AM Radio | 1960s | AM | no | yes | Bedroom | a cheap, shrill little set with a buzzy speaker, the kind kids took to bed for the ballgame or the top 40; 320–3000 Hz |
| table-transistor-1966 | AM/FM Transistor Table Radio | 1966 | FM mono | no | yes | Kitchen | 4" speaker in plastic, 200–7000 Hz, 1.2 kHz honk |
| ballgame-1971 | Ballgame AM Portable | 1971 | AM | no | yes | Outdoors | 3" speaker, 300–3500 Hz, night static, fading, AGC pumping |
| panasonic-panapet | Panasonic Panapet R-70 | 1970s | AM | no | yes | Bedroom | the hollow ball gives AM a cupped, hollow tone with a bump in the middle; 250–3500 Hz |
| multiband-1976 | Multi-Band Portable (AM/FM/Shortwave/Air) | 1976 | FM mono | no | yes | LivingRoom | 5" speaker, 120–8000 Hz, full for a portable |
| pocket-stereo-1984 | Pocket AM/FM Stereo with Earbuds | 1984 | FM | yes | yes | None | foam earbuds, little bass, peaky 3–5 kHz, full stereo, hiss |
| realistic-pocket-amfm | Realistic Pocket AM/FM Radio | 1980s | FM mono | no | yes | None | fM is brighter and wider than the old AM pocket sets, through a small, honky speaker; 250–7000 Hz |
| sony-srf39fp | Sony SRF-39FP Walkman | 1990s | AM | no | yes | None | it pulls distant AM stations in clearly and quietly, heard close up through earbuds; 150–4200 Hz |
| sony-srf59 | Sony SRF-59 Walkman | 2000s | FM | yes | yes | None | fM stereo through earbuds: close, bright and full, with a little hiss on weaker stations; 30–15000 Hz |
| panasonic-rf-p50 | Panasonic RF-P50 | 2010s | AM | no | yes | None | clearer and quieter than the old transistor sets, but still small, thin and nasal; 250–3600 Hz |
| **clock** | **Clock Radios** | | | | | | Bedside radios, from motor-driven clocks and flip numbers to sunrise lamps. |
| ge-clock-radio | GE Alarm Clock Radio | 1970s | AM | no | no | Bedroom | warm, muffled AM with the faint hum of the clock motor underneath; 200–3400 Hz |
| flip-clock-1972 | Flip-Number Clock Radio | 1972 | FM mono | no | no | Bedroom | 3" speaker, wood-grain plastic, 250–6000 Hz, faint clock-motor hum |
| panasonic-flip-clock | Panasonic Flip-Number Clock Radio | 1970s | FM mono | no | no | Bedroom | smoother and fuller than other flip clocks, with clear FM voices and the soft whir of the clock motor; 110–8000 Hz |
| realistic-chronomatic | Realistic Chronomatic Clock Radio | 1980s | FM mono | no | no | Bedroom | boxy and nasal, with a faint transformer hum under the music; 180–6000 Hz |
| led-clock-1985 | Red LED Clock Radio | 1985 | FM mono | no | no | Bedroom | 2½" speaker, thin plastic, 320–6500 Hz, transformer buzz, distorts loud |
| sony-dream-machine | Sony Dream Machine Clock Radio | 1980s–90s | FM mono | no | no | Bedroom | rounder and more polished than most bedside radios, with a gentle low end and smooth, clear voices; 100–9000 Hz |
| dual-alarm-1996 | Dual-Alarm Clock Radio | 1996 | FM mono | no | no | Bedroom | 3" speaker, 220–7500 Hz |
| cd-clock-2002 | CD Clock Radio | 2002 | FM | yes | no | Bedroom | two 2" drivers close together, narrow stereo, 250–9000 Hz, 300 Hz bump |
| emerson-smartset | Emerson SmartSet Clock Radio | 2000s | FM mono | no | no | Bedroom | thin and plasticky, with a small speaker that honks in the lower midrange; 200–8000 Hz |
| ihome-dock-clock | iHome Dock Clock Radio | 2008 | FM | yes | no | Bedroom | two small speakers give a narrow stereo spread, a pumped-up bass bump and a hard, compressed edge; 60–14000 Hz |
| hotel-clock-2008 | Hotel Nightstand Clock Radio | 2008 | FM mono | no | no | Bedroom | 3" speaker, boxy 600 Hz honk |
| projection-clock-2012 | Projection Clock Radio | 2012 | FM mono | no | no | Bedroom | 1½" speaker, 500–7000 Hz |
| sunrise-lamp-2020 | Sunrise Alarm Lamp Radio | 2020 | FM mono | no | no | Bedroom | 2" speaker in a plastic dome, hollow 700 Hz |
| **portable** | **Portable and Tabletop Radios** | | | | | | Portables and table radios for the kitchen, workshop, shower and living room. |
| realistic-patrolman | Realistic Patrolman Multiband Portable | 1970s | AM | no | yes | Garage | its roomy speaker gives AM a fuller, rounder sound than a pocket set; 150–4200 Hz |
| ge-superadio | GE Superadio | 1980s | AM | no | yes | LivingRoom | a woofer and a tweeter give AM an unusually wide, full sound; 60–6500 Hz |
| personal-stereo-1990 | Personal Cassette Player with FM | 1990 | FM | yes | yes | None | foam headphones 60–15000 Hz, 2 kHz dip, bass hump, hiss |
| bose-wave-radio | Bose Wave Radio | 1990s | FM | yes | no | Bedroom | a folded waveguide inside the small box gives it deep, boomy bass for its size, with soft, polished treble; 40–13000 Hz |
| sports-radio-1995 | Rugged Sports Radio | 1995 | FM mono | no | yes | Outdoors | 3" speaker behind sealed grille, 300–6000 Hz, muffled |
| tivoli-model-one | Tivoli Audio Model One | 2000s | FM mono | no | no | Kitchen | warm and rounded, with more bass than its size suggests and a smooth, unfussy top; 60–11000 Hz |
| shower-radio | Shower Radio | 2000s | FM mono | no | yes | Bathroom | 2" waterproof speaker, 500–6000 Hz |
| kitchen-undercab-2004 | Under-Cabinet Kitchen Radio | 2004 | FM | yes | no | Kitchen | two 2" speakers firing at the counter, 250–9000 Hz, counter reflection |
| sangean-wr11 | Sangean WR-11 Wood Table Radio | 2000s | FM mono | no | no | LivingRoom | its wooden cabinet gives a deep, resonant bass and a bright, open voice; 50–10000 Hz |
| wood-tabletop-modern | Modern Wooden Tabletop Radio | 2010s | FM mono | no | no | LivingRoom | one 3" full-range in a wood bass-reflex box, warm |
| ccrane-ccradio-2e | C. Crane CCRadio-2E | 2010s | AM | no | yes | Kitchen | voices come through clear and forward, over less static than most radios let through; 100–5200 Hz |
| jobsite-2016 | Jobsite Radio | 2016 | FM | yes | yes | Garage | two 4" drivers in a roll cage, loud mids, hard limiting |
| **boombox** | **Boomboxes** | | | | | | Big stereo boomboxes of the 1980s. |
| boombox-1983 | Dual-Cassette Boombox | 1983 | FM | yes | yes | LivingRoom | two 5" woofers + tweeters, 90–12000 Hz, loudness boost, narrow stereo |
| jvc-rc-m90 | JVC RC-M90 | 1983 | FM | yes | yes | Outdoors | punchy bass, a forward midrange, crisp highs and a wide stereo spread; 30–15000 Hz |
| sharp-gf-777 | Sharp GF-777 | 1983 | FM | yes | yes | Outdoors | deep and booming, made to be played loud outside; 25–14000 Hz |
| conion-boombox | Conion Boombox | 1980s | FM | yes | yes | Garage | bright and aggressive, with a hard-hitting midrange that cuts through a noisy room; 40–13000 Hz |
| lasonic-boombox | Lasonic Boombox | 1980s | FM | yes | yes | LivingRoom | a big scooped sound: booming bass and sizzling highs with the middle pulled back; 30–15000 Hz |
| big-boombox-1986 | Big Shoulder Boombox | 1986 | FM | yes | yes | Outdoors | two 6½" woofers, EQ smile, 60–14000 Hz, deep bass, breaks up when driven |
| sony-boombox | Sony Boombox | 1980s | FM | yes | yes | Bedroom | balanced and refined rather than loud, with an even tone and a moderate stereo spread; 40–14000 Hz |
| **weather** | **Weather Radios** | | | | | | NOAA weather receivers and hand-crank emergency radios. |
| realistic-weatheradio | Realistic Weatheradio | 1990s | Weather | no | yes | Bedroom | a narrow, boxy forecast voice from a small plastic case, with a little more body than a handheld; 280–3200 Hz |
| noaa-desktop | NOAA Weather Radio (desktop) | 2000s | Weather | no | yes | Kitchen | narrowband FM 300–3000 Hz, 2" speaker, squelch bursts when weak |
| midland-wr120 | Midland WR-120 | 2000s | Weather | no | yes | Kitchen | its small speaker is tuned for the forecast voice: tight, bright and a little hard; 350–3600 Hz |
| noaa-handheld | Handheld Weather Radio | 2010s | Weather | no | yes | None | 1½" speaker, 450–3000 Hz, more hiss |
| crank-emergency | Hand-Crank Emergency Radio | 2010s | FM mono | no | yes | Outdoors | 2" speaker, 400–5000 Hz, thin |
| sangean-weather-alert | Sangean Weather Alert Radio | 2010s | Weather | no | yes | LivingRoom | fuller and calmer than most weather radios, so the forecast is easy to listen to for a long time; 250–3600 Hz |
| eton-frx3 | Eton FRX3 Hand-Crank Radio | 2010s | Weather | no | yes | Outdoors | a tiny speaker in a rugged plastic case: thin, buzzy and shrill when turned up; 400–3100 Hz |
| **car** | **Car Radios** | | | | | | Car radios, from 1950s tube sets to today's HD Radio dashboards. |
| motorola-tube-car | Motorola Tube Car Radio | 1950s | AM | no | no | Car | its vibrator power supply puts a raspy buzz under the music, and the engine's ignition clicks come through on weak stations; 150–3500 Hz, vibrator buzz, ignition noise |
| car-1957 | AM Dashboard Radio | 1957 | AM | no | no | Car | 6×9 dash speaker at the windshield, 150–4000 Hz, vibrator buzz ~115 Hz |
| delco-am-dash | Delco AM Radio (GM Dashboard) | 1960s | AM | no | no | Car | one dash speaker gives AM a warm, slightly hollow sound, with ignition noise on weak stations; 120–5000 Hz, ignition noise |
| becker-mexico | Becker Mexico | 1960s | FM mono | no | no | Car | smooth and clear on FM, fuller and better balanced than American dashboard radios of its day; 80–10000 Hz, multipath |
| car-1968 | Push-Button AM/FM Car Radio | 1968 | FM mono | no | no | Car | single dash speaker, 150–8000 Hz, multipath flutter when weak |
| car-1978 | 8-Track Car Stereo | 1978 | FM | yes | no | Car | four speakers, 80–12000 Hz, warm, flutter, alternator whine when weak |
| blaupunkt-cassette | Blaupunkt Cassette Car Stereo | 1980s | FM | yes | no | Car | crisp, detailed European sound with a tight bass and a clear presence that stands up to road noise; 50–14000 Hz, multipath |
| car-1992 | Cassette Head Unit with 6x9s | 1992 | FM | yes | no | Car | punchy 60 Hz, bright treble |
| bose-factory-car | Bose Factory Car Audio | 1990s | FM | yes | no | Car | full and warm, with a strong low end and a smooth, rolled-off top; 35–14000 Hz, multipath |
| pioneer-cd-head | Pioneer CD Head Unit | 2000s | FM | yes | no | Car | loud and punchy with a V-shaped sound: boosted bass, a dipped middle and sparkly highs; 30–15000 Hz, multipath |
| car-2008 | Factory CD Car Stereo | 2008 | FM | yes | no | Car | clean 50–15000 Hz, cabin boom 70 Hz |
| car-satellite | Satellite Radio Car Receiver | 2010s | Satellite | yes | no | Car | low-bitrate artifacts above 11 kHz, dropouts under bridges when weak |
| kenwood-hd-head | Kenwood HD Radio Head Unit | 2010s | HD | yes | no | Car | clean and lively, and it locks onto digital fairly quickly, though weak spots send it back to analog FM; 30–15000 Hz, HD lock ~4s, 0.5s blend, slips up to 60 ms, hold -0.03, multipath, HD1 codec q0.82 |
| car-2022-hd | Modern Car Dashboard with HD Radio | 2022 | HD | yes | no | Car | HD1 digital, blends to FM when weak |
| **home** | **Home Stereos and Tuners** | | | | | | Console stereos, receivers, shelf systems and hi-fi tuners. |
| zenith-console | Zenith Console Stereo | 1960s | FM | yes | no | LivingRoom | warm and full, with a soft treble and a gentle tube hum; 30–12000 Hz |
| console-stereo-1965 | Stereo Console | 1965 | FM | yes | no | LivingRoom | 12" woofers + horns in one cabinet, 50–13000 Hz, warm |
| magnavox-astro-sonic | Magnavox Astro-Sonic Console Stereo | 1960s | FM | yes | no | LivingRoom | cleaner and brighter than the tube consoles, with a wide spread between the cabinet's two ends; 30–14000 Hz |
| marantz-2270 | Marantz 2270 | 1971 | FM | yes | no | LivingRoom | the classic warm Marantz sound: rich lows, sweet mids and a soft top end; 20–15000 Hz |
| mcintosh-mr78 | McIntosh MR78 FM Tuner | 1970s | FM | yes | no | LivingRoom | quiet, dense and warm, and it holds weak stations steady with very little hiss; 15–15000 Hz |
| sansui-9090 | Sansui 9090 | 1975 | FM | yes | no | LivingRoom | punchy and forward, with tight bass and bright, detailed highs; 20–15000 Hz |
| receiver-1977 | Silver-Faced Stereo Receiver | 1977 | FM | yes | no | LivingRoom | bookshelf speakers, warm, rolled highs 14 kHz |
| pioneer-sx1980 | Pioneer SX-1980 | 1978 | FM | yes | no | LivingRoom | deep, effortless bass and a big, open sound; 15–15000 Hz |
| technics-receiver | Technics Stereo Receiver | 1980s | FM | yes | no | Bedroom | clean and cool, with crisp, bright treble and a slightly lean midrange; 20–15000 Hz |
| shelf-system-1997 | Shelf Stereo Mini System | 1997 | FM | yes | no | LivingRoom | bass boost, glossy treble |
| audiophile-tuner | Audiophile FM Tuner | 2000s | FM | yes | no | LivingRoom | cleanest FM, 20–15000 Hz |
| **digital** | **HD Radio, DAB and Satellite** | | | | | | HD Radio, DAB, satellite and internet radios. |
| dab-first-gen | First-Generation DAB Radio | 1999 | DAB | yes | no | LivingRoom | metallic MP2, swishy highs |
| pure-evoke | Pure Evoke DAB Radio | 2000s | DAB | no | no | Kitchen | warm and woody, with the swirly, metallic edge of early digital radio; from 80 Hz, DABMP2 codec q0.55 |
| xm-skyfi | Delphi SkyFi XM Receiver (via FM) | 2000s | Satellite | yes | no | Car | satellite sound with FM hiss on top and a narrowed stereo picture; 40–15000 Hz, FM-transmitter hiss, Satellite codec q0.4 |
| sirius-starmate | Sirius Starmate Satellite Receiver | 2000s | Satellite | yes | no | Car | swishy, thin satellite sound, with short dropouts when the sky is blocked; from 50 Hz, Satellite codec q0.3 |
| radiosophy-hd100 | Radiosophy HD100 | 2006 | HD | no | no | Kitchen | it is slow to lock onto the digital signal and switches to and from analog abruptly, often with a jump in time; 80–14000 Hz, HD lock ~6s, 0.08s blend, slips up to 120 ms, hold -0.05, HD1 codec q0.8 |
| polk-i-sonic | Polk Audio I-Sonic | 2006 | HD | yes | no | LivingRoom | a full, punchy stereo sound with real bass and a smooth blend between analog and digital; 40–15000 Hz, HD lock ~4.5s, 0.4s blend, slips up to 60 ms, hold +0.02, HD1 codec q0.85 |
| boston-recepter-hd | Boston Acoustics Recepter Radio HD | 2007 | HD | no | no | Bedroom | one speaker but a full, rounded tone, and an even, gentle blend between analog and digital; 60–14000 Hz, HD lock ~5s, 0.25s blend, slips up to 90 ms, hold +0, HD1 codec q0.85 |
| sony-xdr-f1hd | Sony XDR-F1HD Tuner | 2007 | HD | yes | no | LivingRoom | it locks quickly and holds the digital signal where other radios fall back to analog; 20–15000 Hz, HD lock ~3.5s, 0.3s blend, slips up to 40 ms, hold +0.15, HD1 codec q0.9 |
| insignia-ns-hd01 | Insignia NS-HD01 Pocket HD Radio | 2009 | HD | yes | yes | None | weak signals send it back to hissy analog often, and the switch can jump back and forth in time; 30–15000 Hz, HD lock ~5.5s, 0.15s blend, slips up to 100 ms, hold -0.1, HD1 codec q0.75 |
| hd-tabletop | HD Radio Tabletop Receiver (HD1) | 2010s | HD | yes | no | LivingRoom | clean to 15 kHz; weak → blends to analog FM |
| hd-subchannel | HD Radio on an HD2/HD3 Channel | 2010s | HD | yes | no | LivingRoom | low-bitrate, ~11 kHz, swirly highs; weak → dropouts (no analog backup) |
| hd-portable | HD Radio Portable | 2010s | HD | yes | yes | None | small speakers, audible digital/analog blending when weak |
| sangean-hd-portable | Sangean HD Radio Portable | 2010s | HD | no | yes | Kitchen | a clear, compact mono speaker and a quick, clean blend between analog and digital; 100–14000 Hz, HD lock ~4s, 0.2s blend, slips up to 50 ms, hold -0.04, HD1 codec q0.8 |
| sangean-hdr18 | Sangean HDR-18 | 2010s | HD | no | no | LivingRoom | a warm wooden cabinet and a slow, smooth blend that hides the change between analog and digital; 60–14000 Hz, HD lock ~4s, 0.6s blend, slips up to 30 ms, hold +0.03, HD1 codec q0.85 |
| satellite-dock | Satellite Radio Home Dock | 2010s | Satellite | yes | no | LivingRoom | low-bitrate digital, dock speaker |
| wifi-radio | Wi-Fi Internet Radio | 2010s | Direct | no | no | Kitchen | the stream through a 3" speaker |
| roberts-revival | Roberts Revival DAB Radio | 2010s | DAB | no | yes | LivingRoom | warm and soft-edged, with DAB+ sound that is cleaner than the early DAB sets; from 90 Hz, DABPlus codec q0.5 |
| dab-plus | DAB+ Digital Portable | 2015 | DAB | yes | yes | Kitchen | HE-AAC v2 artifacts; weak → "bubbling mud" |
| **shortwave** | **Shortwave and World Band** | | | | | | World band portables, communications receivers and longwave. |
| zenith-trans-oceanic | Zenith Trans-Oceanic | 1950s | Shortwave | no | yes | Outdoors | warm tube sound from a good-sized speaker, with the deep fades, flutter and fading distortion of shortwave; 150–3800 Hz |
| hallicrafters-s38 | Hallicrafters S-38 | 1950s | Shortwave | no | no | Garage | broad and noisy, with hum from its simple power supply and a small built-in speaker; 200–4500 Hz |
| comm-receiver-1955 | Tube Communications Receiver | 1955 | Shortwave | no | no | None | 2.4 kHz filter, deep fading, hum |
| realistic-dx160 | Realistic DX-160 | 1975 | Shortwave | no | no | Bedroom | brighter and harder-edged than the tube receivers before it, with a little transformer hum; 220–3800 Hz |
| panasonic-rf2200 | Panasonic RF-2200 | 1976 | Shortwave | no | yes | LivingRoom | a large speaker gives shortwave a full, forward voice; 120–4500 Hz |
| longwave | Longwave Receiver | 1980s | Longwave | no | no | LivingRoom | very narrow, steady, slow fades |
| world-band-1985 | World Band Portable | 1985 | Shortwave | no | yes | None | 4 kHz, selective fading, whistles, static crashes |
| sony-icf2010 | Sony ICF-2010 | 1985 | Shortwave | no | yes | None | its synchronous detector keeps fading stations steady and clean, without the harsh distortion of ordinary receivers; 120–4800 Hz, synchronous detector |
| grundig-satellit-700 | Grundig Satellit 700 | 1990s | Shortwave | no | yes | LivingRoom | steady, clean fades and a rich, deep sound from its large speaker; 100–5000 Hz, synchronous detector |
| sangean-ats909x | Sangean ATS-909X | 2010s | Shortwave | no | yes | Kitchen | bright, crisp and detailed, but with no synchronous detector, so deep fades still distort; 150–5000 Hz |
| tecsun-pl880 | Tecsun PL-880 | 2014 | Shortwave | no | yes | None | clean and full for its size, and its digital filters quietly mute the noise on weak signals; 120–5000 Hz, soft mute |
| dsp-pocket-shortwave | Pocket Shortwave Receiver (DSP) | 2015 | Shortwave | no | yes | None | cleaner, soft-mute when weak |
| **transceiver** | **Transceivers and CB Radios** | | | | | | Ham transceivers, CB radios and walkie-talkies. |
| collins-kwm2 | Collins KWM-2 | 1960s | SSB | no | no | LivingRoom | its mechanical filter gives voices a narrow, clean and very steady sound, warmed by tube audio; 380–2500 Hz, hang AGC 250 ms, far-end TX processing 0.3 |
| heathkit-hw101 | Heathkit HW-101 | 1970s | SSB | no | no | Garage | narrow and a little rough, with tube hum and a small speaker; 350–2700 Hz, hang AGC 150 ms, far-end TX processing 0.35 |
| cobra-29 | Cobra 29 CB Radio | 1970s | CB (AM) | no | no | Car | pinched, hard-driven AM voices through a busy noise limiter, with squelch bursts and ignition noise from the road; 300–2800 Hz, far-end TX processing 0.55, ignition noise |
| ham-transceiver | Amateur Radio Transceiver (AM) | 2000s | AM | no | no | None | 3 kHz, strong AGC, 4" external speaker |
| motorola-talkabout | Motorola Talkabout Two-Way Radio | 2000s | Two-way FM | no | yes | Outdoors | narrow, compressed voices from a tiny speaker that flutter as you walk around, with squelch bursts between calls; 300–2600 Hz, far-end TX processing 0.45, multipath |
| kenwood-ts590 | Kenwood TS-590 | 2010s | SSB | no | no | None | clean single-sideband voices, with gentle DSP noise reduction taking the edge off the hiss; 350–2600 Hz, DSP noise reduction 0.35, hang AGC 120 ms, far-end TX processing 0.3 |
| baofeng-uv5r | Baofeng UV-5R | 2010s | Two-way FM | no | yes | None | harsh and tinny, with clipped, overdriven voices and a hissy squelch; 400–3000 Hz, far-end TX processing 0.7 |
| yaesu-ft991a | Yaesu FT-991A | 2010s | Two-way FM | no | no | LivingRoom | clear, full voices for two-way radio, with a squelch burst as each call ends; 300–3000 Hz, far-end TX processing 0.35 |
| icom-ic7300 | Icom IC-7300 | 2016 | SSB | no | no | None | strong DSP noise reduction strips away the hiss, leaving voices clean but slightly watery; 300–2900 Hz, DSP noise reduction 0.75, hang AGC 100 ms, far-end TX processing 0.3 |
| **scanner** | **Police Scanners** | | | | | | Police, fire and weather scanners, from crystal-controlled sets to today's digital trunking scanners. |
| uniden-bearcat | Uniden Bearcat Scanner | 1990s | Scanner | no | no | Kitchen | fuller and less piercing than a handheld, with squelch bursts between transmissions; 250–3000 Hz |
| scanner | Police and Fire Scanner | 1990s | Scanner | no | yes | None | narrowband FM 300–3000 Hz, squelch tails |
| **modern** | **Speakers, Phones and Earbuds** | | | | | | Smart speakers, Bluetooth speakers, phones, laptops and earbuds. |
| pillow-speaker | Pillow Speaker | 2010s | Direct | no | no | None | muffled, 100–3000 Hz |
| wired-earbuds | Wired Earbuds | 2010s | Direct | yes | no | None | 40–16000 Hz, light bass |
| jbl-flip | JBL Flip Bluetooth Speaker | 2010s | Direct | yes | yes | Outdoors | punchy, boosted bass and a bright, energetic top, with the occasional Bluetooth hiccup; Bluetooth codec q0.75 |
| amazon-echo-dot | Amazon Echo Dot | 2010s | Direct | no | no | Kitchen | a small speaker that is fine for voices but thin on music, with little real bass |
| apple-earpods | Apple EarPods | 2012 | Direct | yes | no | None | bright and forward with light bass, since they sit loosely in the ear rather than sealing it |
| bose-soundlink-mini | Bose SoundLink Mini | 2013 | Direct | no | yes | Kitchen | remarkably deep, round bass for such a small box, with a smooth, slightly soft top; Bluetooth codec q0.75 |
| bluetooth-mini | Bluetooth Mini Speaker | 2016 | Direct | no | yes | Outdoors | passive-radiator bump, codec swish |
| sonos-one | Sonos One | 2017 | Direct | no | no | LivingRoom | balanced and full, with tight bass and clear, even treble: the most hi-fi of the smart speakers here |
| smart-speaker | Smart Speaker | 2018 | Direct | no | no | Kitchen | 3" woofer + tweeter, DSP loudness, limiter |
| smart-speaker-mini | Mini Smart Speaker | 2019 | Direct | no | no | Bedroom | 1.6" driver, limiter pumping |
| google-nest-mini | Google Nest Mini | 2019 | Direct | no | no | Bedroom | a tiny fabric-covered speaker with a boosted upper bass that makes music sound bigger than it is, but boomy and closed-in |
| phone-speaker | Phone Speaker | 2020 | Direct | no | yes | None | 600–9000 Hz, harsh, squashed |
| laptop-speakers | Laptop Speakers | 2020 | Direct | yes | yes | None | 250–15000 Hz, thin stereo |
| apple-homepod-mini | Apple HomePod mini | 2020 | Direct | no | no | LivingRoom | a small sphere with surprisingly deep, controlled bass and a smooth, room-filling sound for its size |
| iphone-speaker | iPhone Speakers | 2020s | Direct | yes | yes | None | clear and loud for a phone, with a little stereo spread but almost no bass |

147 hand-voiced radios in 13 categories, written out in core/profiles.cpp (the table above, in catalog
order). Each has a brand and a model for the Type → Brand → Model menus: the original and the 61 typical
radios of their era have brand "" and a short descriptive model ("Flip-Number Clock Radio"); the 85
modeled on real radios have the maker and model as people know them ("Sony", "ICF-2010"). The catalog is sorted by
category only, so typical radios keep this order; app_core's modelsOf() sorts a brand's models by model
number. Radios named after a brand and model are "Modeled on" that radio: voiced from its known character
(speaker size and cabinet, bandwidth, detector, AGC, HD behavior), with no invented specifications. Where
the exact model was uncertain the name says brand + type (e.g. "GE Alarm Clock Radio", era 1970s). The
ids of these 147 never change (settings and favorites keep them).

### Researched models: one data row each (core/dsp_model_table.h)

Every researched model is one row of facts in core/dsp_model_table.h (the row is defined in
core/dsp_models.h). There is no code per model: the row's facts, family and variant produce its sound.

    {id, type, brand, model, family, era, bands, stereo, speaker inches, speakers, tweeters, cabinet,
     power, circuit, audio watts, AM bandwidth kHz, AGC, features, salt, vsalt, voice, name, description}

- **type** is one of the 13 category ids. **bands** and **features** are bit sets (`bAM | bFM | bSW`,
  `ftSync | ftHiFi`). **cabinet**, **power**, **circuit**, the watts and the AM bandwidth are 0 for "typical
  for the type and era"; **AGC** is -1 for typical, 0 none, 1 light, 2 strong. **era** is the research's
  year, tidied ("1965", "1970s", "early 1990s", "1954–1962", "until 1962"), or "" when the research gives
  none: the menus then show no era, and the voicer uses a typical year for the kind (typicalYear: tube sets
  1946, pocket radios 1962 if AM only else 1978, clock radios 1995, hi-fi 1977, digital 2008, weather 2005,
  transceivers 1990, speakers 2017, others 1985). Unknown facts stay typical; nothing is invented.
- voiceModel() in core/profiles.cpp turns the facts into engine settings: circuit → amplifier, hiss and
  drive (a hi-fi set's transistor amplifier counts as clean); power → mains hum, a car's vibrator buzz,
  battery sag; audio watts → headroom (a few hundred milliwatts clip on peaks); bands → the band, receiver
  bandwidth and AGC; speaker size, count and cabinet → speaker resonance, roll-off, cabinet reflections and
  resonance; type → room; HD/DAB/satellite/Bluetooth → codec and HD timing.
- **family**: models of one family (7-4612A, B and C) share a signature drawn from brand + family +
  salt: speaker resonance and roll-off, four driver/cabinet peaks or dips (hi-fi: five, plus its
  speakers' overall voicing and edge reflection), cabinet box, receiver sensitivity (background noise),
  AGC, drive, stereo width, HD timing. Each model then differs a little from its family, never by zero:
  drawn from its id + vsalt (resonance 3–8%, roll-off 4–10%, every peak 0.5–1.4 dB and 4–10% in
  frequency, hiss). A family is one kind of radio.
- **voice** (usually empty): words, separated by commas, that correct a voicing heard to be off, e.g.
  `bass+2, presence-1.5, peak=1200:3:1.4, hiss*0.5, room=kitchen`. bass/mid/presence/treble ±dB,
  peak=Hz:dB:Q, fs* / hi* / rx* (speaker resonance, roll-off, receiver bandwidth), q+, hiss* / hum* /
  static* / agc*, drive+, width=, room= (a room's name, or none). The demo reports words it does not
  know.
- **name** is "" so the display is the short brand and model ("GE 7-4612A"; shortBrand turns "General
  Electric" into GE and any "Radio Shack (X)" into X: Realistic, Optimus, Archer, Micronta), without
  saying the brand twice when the model starts with it ("Google Home", "Electra Bearcat 101");
  **description** starts "Modeled on the …" and uses only researched facts.

Rules the demo checks: ids unique, lower case with hyphens; type + brand + model unique; any era has a
year (only researched models may have none); researched descriptions start "Modeled on the"; a family's
rows share one type and one salt.

### Generating the rows: tools/gen_model_table.py

The table is written by `python3 -I tools/gen_model_table.py` from docs/radio_models_all.json (which
tools/merge_radio_models.py merges from the research files in docs/radio_models/). Do not edit the table
by hand: change the research, run the generator (`make dsp-models`), then `make dsp-salts` (again
while the demo still finds radios alike) and rebuild the apps.

- **Ids** are lower-case ASCII from the short brand and the model ("ge-7-4612a", "realistic-dx-394"),
  never one of the hand-voiced ids; a clash gets "-2". A model already in the table keeps its id, its place
  and its salts, so re-running changes nothing that is released; new models are added at the end.
- **Same radio as a hand-voiced one** (same brand and model, ignoring case, spaces and punctuation): left to
  the hand-voiced radio, no second row. **Entries that look wrong** (SKIP in the script: misspelt model
  numbers, a catalog number listed beside its model, one scanner under two brand spellings) are left out.
  The generator lists both.
- **type** from the research ("speaker" becomes modern); **brand** and **model** exactly as researched.
- **family**: the research family where it is one design. A research "family" of more than 8 models is a
  product line (Sony's 134 Dream Machine clock radios), and so is a series named by its model-number
  prefix (Tecsun "PL": PL-380, PL-660, PL-880); their models are grouped by model number instead, and so
  are models with no research family. Letter and suffix versions share a family: 7-4612A/B/C
  and 7-4612BKB → 7-4612, AJ3231/12 → AJ3231, 7-4813A joins the 7-4813's family. A family that spans two
  kinds becomes one per kind.
- **bands** from the research's bands and modes, the product name, circuit and features (AM, MW, FM,
  stereo, LW, SW, NOAA weather, TV, air, HD Radio, DAB/DAB+, Sirius/XM, internet, Bluetooth, CB, SSB,
  FRS/GMRS and ham FM, scanner ranges). Nothing stated: the kind's typical bands (tube and pocket radios
  AM; weather radios NOAA + AM/FM; shortwave AM/FM/SW; digital radios what that brand's other digital
  radios receive; transceivers by model prefix and brand: PRO- scanners, TRC- CB, ham brands SSB).
- **speaker** size and count, tweeters, ports and passive radiators, earbuds; **power** (mains, battery,
  both, car, crank; a clock's memory-backup battery does not count); **circuit** (tubes, crystal,
  transistors, IC/PLL, DSP); **audio watts**; **AM bandwidth** (half the widest AM filter; an SSB rig's SSB
  filter); **cabinet** (Bakelite, wood, plastic, metal, leather, rugged, console); **features**
  (synchronous detector, bass boost, earphones, handheld, motor clock); **voice** from plain words about
  the sound in the research's sound notes (bass-heavy or thin, bright or warm).
- **description**: "Modeled on the {short brand} {model}, a {kind} from {era}." The kind is the research's
  product name with the brand and model taken out ("FM/AM clock radio"), or the kind of radio; a product
  line's name is kept where it is a name (Sony's Dream Machine only for its ICF-C clock radios). A second
  sentence gives what the research states: bands, speaker, tubes or transistors, cabinet, a feature or
  two, watts and power. A thin entry just says what kind of radio it is.

GE's 7-4612C and 7-4721 came from the user (no listing online): the 7-4612C is in the 7-4612 family; the
7-4721 has no year, so it is voiced as a typical clock radio, in a family of its own.

### Loudness calibration table (core/dsp_caltable.h)

Every radio is matched in loudness to the original (±2 dB, K-weighted) by a makeup gain and loudness
keeper settings measured on a test signal, about 70 ms of one core per radio and sample rate. With
3,151 of them (radios and HD2 variants) that is 3.8 minutes of one core per rate, so the values for 44.1 and 48 kHz are precomputed in
core/dsp_caltable.h, each matched by a fingerprint of the radio's settings (and of the calibration
method, kCalVersion in core/radio_dsp.cpp). Selecting a radio then
measures nothing. A radio whose settings no longer match (or any radio at another sample rate) is
measured when first selected, on the thread that selects it, and the same brand's models of that type
in the background. `make dsp-caltable` rewrites the table after any change to a radio or to the engine;
the demo fails when the table is out of date. On a loud station (peaks at full scale) a radio that needs
makeup gain, a narrow weather radio or scanner most, goes over on peaks and the limiter takes them down;
its quick release keeps that from costing much loudness (with 120 ms, loud speech came out up to 2 dB
quiet through such radios).

### Distinctness at scale

The demo compares every pair of radios: tone (RMS dB difference of their 1/3-octave spectra, 63 Hz to
10 kHz), background noise (dBFS; anything below -85 counts as silent) and stereo width. Radios of
different families must not be alike: within 1.5 dB in tone, 6 dB in noise and 4 dB in width, in the
same room. A family's models must differ measurably: 0.25 dB in tone, 1.5 dB in noise, 1 dB in width,
or another room. Signatures are random draws, so among thousands of models some pairs come out alike:
with the 3,107 radios, 3,301 of the 4.8 million pairs did before their salts were searched. `make
dsp-salts` runs the demo with `--fix-salts`. For each such pair it gives the newer family (later in the
table) the salt that separates it best, or the newer model of a family a new vsalt. A prediction from the
filter responses ranks the 256 candidates (a new salt should clear 2.2 dB in tone), but it leaves out the
nonlinear parts (of 96 salts predicted clear, 8 came out alike), so the best few are measured before one
is taken: put in the catalog in place of the radio (replaceProfileForTest, for the demo only) and
rendered as section 1 renders it, which is what the next run measures. The search writes the salts into
the table; `make dsp-salts` then rewrites the calibration table and runs the demo again. The researched
models took four rounds (100, 8, 4 and 0 pairs alike after them); only the last measured its candidates.
In December 2026 the police scanners brought 3,458 radios: 349 of the 5.97 million pairs were alike, then 4
after one round, then none. The weather radios and new brands brought 3,991: 380 of the 7.96 million
pairs, and one round of 240 new salts left none.

### Time at scale (Apple M1, 8 cores, 3,107 radios)

Measured with the 3,107 radios (147 hand-voiced, 2,960 researched; 3,151 calibrations per sample rate with
the HD2 variants). The last column is the scale test before the research went in: 2,667 radios from
made-up rows, since removed.

| Step | Time | 2,667 radios |
|---|---|---|
| Generating the 2,960 rows from the research (tools/gen_model_table.py) | 2.1 s | — |
| Building the Mac app after a table change (profiles.cpp, radio_dsp.cpp, a link) | 4.2 s | — |
| Building the Windows exe after a table change | 5.8 s | — |
| Building the demo (one clang++ run) | 5.7 s | — |
| `make dsp-caltable`: measuring every radio at 44.1 and 48 kHz on all cores | 57.6 s; with its two builds 1:09.8 (7:32.4 of CPU) | 53.6 s |
| The same measurements on one core, 48 kHz only (what the table saves) | 3:49.5 | — |
| Selecting a radio | 0.09 ms at most; every radio once 0.003 s (102 s when the whole table is out of date) | — |
| The self-test's radio sounds: every radio for 1 s of audio, one after another | 14.7 s (slowest sangean-hdr-16, 7.1 ms for 1 s of audio); the whole self-test with its network checks 22.0 s | 13.4 s |
| The demo, all checks (`make dspdemo-run`) | 3:23.4 on all cores (21:20.2 of CPU) | 3:15.6 |
| of which every radio at its defaults (section 1) | 2:24.4 | — |
| `make dsp-salts`: the demo with `--fix-salts` (the search 1.7 s, 9 candidates measured), the calibration table, the demo again | 3:25.2 + 1:09.8 + 3:23.4 = 7:58.5 | — |
