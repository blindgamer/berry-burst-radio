Berry Burst Radio for Linux, version 1.0.0

Berry Burst Radio plays live radio stations from all over the world, and can make any station sound like a real radio.

Starting it
Open Berry Burst Radio from the Sound and Video menu, or type berry-burst-radio in a terminal.

Screen readers
Every control has a name that Linda, Orca and other screen readers read. Song titles and connection changes are announced through the screen reader.
Without a screen reader, open Settings and turn on "Also speak announcements with Speech Dispatcher" to hear announcements in your Speech Dispatcher voice.

Sound meters
Now Playing can show signal bars, a signal line and left and right sound levels. They are off unless you want them: open Settings and turn on "Show sound meters". They never make Linda beep.

Keys
F6 and Shift+F6 move between the sidebar, the page and the player bar.
Ctrl+1 to Ctrl+9 open the pages. Ctrl+F is Search, Ctrl+comma is Settings.
Ctrl+P plays or pauses. Ctrl+period stops.
Ctrl+Up and Ctrl+Down change the volume. Ctrl+0 mutes.
Ctrl+D adds to or removes from Favorites. Ctrl+R records. Ctrl+I says what is playing.
Ctrl+B turns Original Sound on and off. Ctrl+N adds a station by its address.
F1 opens Help. Ctrl+Q quits.
In a list, Return plays the station and Delete removes a favorite. The Menu key or Shift+F10 opens the station's menu.
In a drop-down list, Up and Down choose at once. Alt+Down opens it.

Where things are kept
Favorites and settings: ~/.local/share/Berry Burst Radio/library.json
Recordings: the Berry Burst Radio folder in your Music folder, unless you choose another in Settings.

Self-test
Run: berry-burst-radio --selftest --no-audio
It checks stations, streams, decoding, every radio sound and recording, and saves a report in the data folder.
