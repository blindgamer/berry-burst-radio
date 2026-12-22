# Berry Burst Radio — source code

Berry Burst Radio plays live radio stations from all over the world and can make any station sound like
a real radio: 3,991 radios from 314 brands, police scanners and weather radios among them, chosen by
Type of radio, then Brand, then Model. It records what you listen to (AAC, FLAC or WAV, or the stream as
sent, in one file or a file for each song), adds any stream by its address (your own internet radio
station, say), and keeps a list of internet-only stations current by itself (the Internet Radio page).
It has three native versions built from one shared C++17 core:

- **Mac** (`mac/`): AppKit, Objective-C++.
- **Windows** (`win/`): Win32, C++. One statically linked .exe for Windows 10 and 11 (64-bit), no installer.
- **Linux** (`linux/`): GTK 3, C++. Accessible with Linda, Orca and other AT-SPI screen readers.
- **Shared core** (`core/`): stations, streams, player, radio sound engine, library, help text, self-test,
  and its own Ogg Vorbis decoder. MP3 and AAC are decoded by the Mac's and Windows' own decoders.

The design, the keys and the accessibility rules are in `docs/DESIGN.md`. Accessibility comes first: every
control is a standard native control with a spoken name, and everything works from the keyboard with
VoiceOver and TurnOver on Mac and NVDA, JAWS and Narrator on Windows.

Version 1.0.0, 11 December 2026.

## Building on a Mac (how it is made now)

Needs the Xcode command line tools. For the Windows exe, also Homebrew `mingw-w64` and `python3`.

- `make mac` builds `build/mac/BerryBurstRadio.app`. `make install-mac` copies it to /Applications.
- `make mac-zip` builds the portable Mac zip for testers, `build/mac-zip/Berry Burst Radio for Mac.zip`: one
  app for Apple Silicon and Intel Macs (built for each, joined with `lipo`, signed ad hoc, macOS 11 or later),
  Read Me.txt (from `mac/ReadMe.txt`) and Self-test.command. Nothing is installed; data stays in
  ~/Library/Application Support/Berry Burst Radio, as with the installed app.
- `make win` builds `build/win/Berry Burst Radio.exe`, cross-compiled.
- `make win-zip` builds the testers' zip: the exe, Self-test.cmd and Read Me.txt.
- `make cli` builds `build/cli/wdcli`. Then `build/cli/wdcli selftest` checks the whole core (add `--audio`
  to play sound too). `wdcli rectest DIR` writes test recordings into DIR (split by song too); `wdcli inetlist`
  checks the internet-only list and its scanner offline; `wdcli inetscan DIR` runs one real scan, its files in
  DIR. `wdcli play URL --seconds 600 --record DIR --record-what 0-2 --record-split 1` records a live station
  silently, a file for each song, and prints each title and which file the recording is on.

## The app's own station list

Most stations come from the Radio Browser directory, live. The app also carries its own list of stations
Radio Browser doesn't have (iHeartRadio stations in the US, Canada, Mexico, Australia and New Zealand, NOAA
Weather Radio streams from WXRadio, GWES WeatherRadio, weatherUSA and volunteers' own servers, and stations
added by hand), in `core/station_catalog_data.cpp`. To refresh it:

- `python3 -I tools/build_station_catalog.py --fetch --check` downloads the lists again, leaves out what Radio
  Browser already has, tests every stream (about 5 minutes) and writes the file. Then rebuild.
- `python3 -I tools/build_station_catalog.py --fetch-internet --check` also downloads the internet-only
  stations (laut.fm, SomaFM and the Icecast directory), leaves out broadcast stations, scanner and weather
  feeds, tests every stream (about 20 minutes) and writes the file.
- `python3 -I tools/build_station_catalog.py --fetch-weather --check` downloads the weather radio lists
  besides WXRadio's (GWES WeatherRadio, weatherUSA, volunteers' servers, broadcast-weather.net) and tests
  their new streams, one at a time per server.
- `python3 -I tools/build_station_catalog.py --check-added` tests the stations added by hand
  (`tools/added_stations.json`: college football radio networks, a few other stations and weather streams)
  and writes the file. One already on another list isn't added twice. A hand-added station stays on the list
  even when it doesn't answer when tested.
- `python3 -I tools/build_station_catalog.py --check-new` does that and also tests every stream never tested
  before (new stations in the saved lists), without testing the rest again.
- `python3 -I tools/build_station_catalog.py` rebuilds the file from what was last downloaded and tested.

The app keeps the internet-only stations current by itself: once a day while it is open it adds new
stations and follows streams that moved (`core/stream_scanner.*`, its changes kept in `internet streams.json`
in the app's data folder). Nothing comes off the list for being down, however long. Weather radio streams are
never scanned; a weather stream that stops answering switches to a backup stream of the same transmitter, if it
has one.

WXRadio's streams are for direct listening by end users: the app only plays the one the listener chose, and
the tool tests them one at a time. GWES WeatherRadio offers its stream list for building on. weatherUSA's terms
allow personal, non-commercial use that doesn't burden its network: the app plays only the stream the listener
picks, the tool tests its streams one at a time, and volunteers' home servers that weatherUSA relays are
reached only through the relay. Broadcastify's feeds are left out (they are only for licensed apps). So is
SHOUTcast's directory: its terms forbid automated access and copying its directory into another app, and its API
license forbids recording its stations and storing its directory. Nothing about the user is sent; the tool uses
a generic User-Agent.

## Building on Linux (GTK 3)

The Linux version (`linux/`) is GTK 3, C++. It uses libcurl for https (as on the Mac), FFmpeg's libavcodec for
MP3 and AAC decoding and AAC recording, PulseAudio for sound (PipeWire serves it too), and Speech Dispatcher
for the optional spoken announcements. Accessibility: only standard GTK widgets, every control named, combo
boxes named by their label through the labelled-by relation (GTK 3 names a combo box by its choice, which
Linda and Orca read as its value), and announcements sent as ATK notifications, which reach screen readers as
AT-SPI `object:announcement` (Linda and Orca speak them).

- `nix-shell --run 'make linux'` builds `build/linux/berry-burst-radio`; `make linux-cli` builds `build/linux/wdcli`
  (`wdcli selftest` checks the whole core).
- `nix-build` builds the package (`default.nix`): the program, its desktop entry, icons and Read Me.
  `nix profile add -f .` installs it for the user.
- `nix-shell tests/shell.nix --run 'tests/run-private-display-test.sh tests/check_ui.py'` runs the app on a
  private hidden display with its own D-Bus and accessibility bus (never the real desktop, so the running screen
  reader is safe) and checks it through AT-SPI: every page by its key, names, Tab, F6, combo boxes, the radio
  lists and announcements. Set `BBR_DEBUG_FOCUS=1` to log focus changes and keys to the app's log.

## Building on Windows

This should work, but it has not been tried on Windows itself yet.

1. Install MSYS2 from msys2.org and open the "MSYS2 MINGW64" shell.
2. Install the tools:
   `pacman -S --needed make mingw-w64-x86_64-gcc mingw-w64-x86_64-python zip`
3. Go to this folder, then build:
   `make win WIN_CXX=g++ WIN_WINDRES=windres`
4. The program is `build/win/Berry Burst Radio.exe`. `make win-zip WIN_CXX=g++ WIN_WINDRES=windres` makes
   the testers' zip.

`build/icons/BerryBurstRadio.ico` is the app icon. It is made on a Mac by `make icons` and is included in
this zip. Without it the exe gets the standard Windows icon.

## Checks

- **Windows, every build:** `tools/check_win_accessibility.py` runs first. It stops the build if any
  control is drawn by the app itself (owner-drawn), has no name for screen readers, or is not a Tab stop.
  It also stops the build if Type of radio, Brand or Model is not a list.
- **Windows, on a PC:** `Berry Burst Radio.exe --selftest`, or Self-test.cmd. It checks the core and writes
  "Berry Burst Radio self-test.txt".
- **Mac:** `WD_SMOKE_TEST=1 "build/mac/BerryBurstRadio.app/Contents/MacOS/Berry Burst Radio"` opens every
  page without showing the window. It presses real Tab and Shift-Tab, and each page must report "Tab and
  Shift-Tab reach all N controls". It also checks a dialog and works the radio menus with the keys.
- **Mac portable, on a Mac:** `Self-test.command` in the zip runs `"Berry Burst Radio.app/Contents/MacOS/Berry
  Burst Radio" --selftest` and saves "Berry Burst Radio self-test.txt" beside it (or on the Desktop). Before
  handing the zip over, run the self-test and the smoke test from a fresh unzip, natively and with
  `arch -x86_64` (Rosetta) for the Intel half.

## Where the radio choice lives on Windows

- `win/ui_chooser.cpp`: the Type of radio, Brand and Model lists, shared by Now Playing and Radio Sound.
  It fills them, switches the sound as you arrow, and says "Radio: …" once arrowing pauses.
- `win/ui_now.cpp` and `win/ui_sound.cpp`: the two pages that hold the lists.
- `win/ui_page.cpp`: every control is made here, with its screen reader name (`Page::addList` and the
  others).
- `win/ui_app.cpp`: the window and Tab and F6 handling (`IsDialogMessage`). Screen reader names are set in
  `App::setAccName`, using IAccPropServices. Announcements go through `App::announce`: the NVDA controller
  client if present, otherwise UI Automation notifications.
- `core/app_core.cpp`: the catalog behind the lists (`radioTypes`, `brandsOfType`, `modelsOf`) and what
  choosing does (`selectCategory`, `selectBrand`, `selectProfile`). The Mac shares it.

## License

Copyright (C) 2026 Jessy M.

Berry Burst Radio is free software: you can share it and change it under the terms of the GNU General Public
License, version 3 or (at your choice) any later version. It comes with no warranty. The full text is in `LICENSE`.
