// Shared commands and announcements for both user interfaces.
#include "app_core.h"
#include "stream_scanner.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>

#include "catalog.h"
#include "platform.h"
#include "recorder.h"
#include "stream.h"

namespace wd {

const std::vector<PageInfo>& pages() {
  static const std::vector<PageInfo> p = {
      {"now", "Listen", "Now Playing", "1"},
      {"favorites", "Listen", "Favorites", "2"},
      {"recent", "Listen", "Recently Played", "3"},
      {"search", "Discover", "Search", "F"},
      {"popular", "Discover", "Popular Worldwide", "5"},
      {"trending", "Discover", "Trending Now", ""},
      {"near", "Discover", "Near Me", "6"},
      {"hd", "Discover", "HD Radio", "7"},
      {"internet", "Discover", "Internet Radio", ""},
      {"countries", "Discover", "Countries", "8"},
      {"genres", "Discover", "Genres", "9"},
      {"languages", "Discover", "Languages", ""},
      {"sound", "Sound", "Radio Sound", "4"},
      {"settings", "App", "Settings", ","},
  };
  return p;
}

const std::vector<KeyCommand>& keyCommands() {
  static const std::vector<KeyCommand> k = {
      {"play_pause", "Play/Pause", "\xE2\x8C\x98P", "Ctrl+P"},
      {"stop", "Stop", "\xE2\x8C\x98.", "Ctrl+."},
      {"prev_fav", "Previous Favorite", "\xE2\x8C\x98[", "Ctrl+["},
      {"next_fav", "Next Favorite", "\xE2\x8C\x98]", "Ctrl+]"},
      {"vol_up", "Volume Up", "\xE2\x8C\x98\xE2\x86\x91", "Ctrl+Up"},
      {"vol_down", "Volume Down", "\xE2\x8C\x98\xE2\x86\x93", "Ctrl+Down"},
      {"mute", "Mute", "\xE2\x8C\x98" "0", "Ctrl+0"},
      {"record", "Record", "\xE2\x8C\x98R", "Ctrl+R"},
      {"favorite", "Add to Favorites", "\xE2\x8C\x98" "D", "Ctrl+D"},
      {"add_address", "Add Station by Address\xE2\x80\xA6", "\xE2\x8C\x98N", "Ctrl+N"},
      {"whats_playing", "What's Playing", "\xE2\x8C\x98I", "Ctrl+I"},
      {"original", "Original Sound", "\xE2\x8C\x98" "B", "Ctrl+B"},
      {"help", "Berry Burst Radio Help", "\xE2\x8C\x98?", "F1"},
      {"pane", "Move to the Next Part of the Window", "", "F6"},
  };
  return k;
}

std::string helpText(bool forMac) {
  const char* mod = forMac ? "Command" : "Ctrl";
  std::string t;
  t += "Berry Burst Radio Help\n\n";
  t += "Berry Burst Radio plays live radio stations from all over the world, about 68,000 of them in 234 countries, "
       "straight from the stations themselves. The station list comes from the free, open Radio Browser "
       "directory (radio-browser.info), plus " + catalogSummary() + ". Berry Burst Radio can also make any "
       "station sound like a real radio: a 1930s cathedral set, a pocket transistor, a clock radio, a weather "
       "radio, a police scanner, a car radio, a boombox, HD Radio, shortwave and many more.\n\n";
  t += "Getting around\n";
  t += "The window has a sidebar with four groups. Listen: Now Playing, Favorites, Recently Played. Discover: "
       "Search, Popular Worldwide, Trending Now, Near Me, HD Radio, Internet Radio, Countries, Genres, Languages. "
       "Sound: Radio "
       "Sound. App: Settings. Every page is also in the Go menu. ";
  t += forMac ? "With VoiceOver or TurnOver, move between the sidebar and the page as usual. Tab and Shift-Tab "
                "reach every control, whatever the Keyboard navigation setting in System Settings.\n\n"
              : "Press F6 to move between the sidebar, the page and the player bar.\n\n";
  t += "Playing\n";
  t += "Now Playing is the main screen. When Berry Burst Radio opens it offers to pick up where you left off with a "
       "Resume button, or you can choose something else from Favorites or Search. In any station list, press "
       "Return or double-click a station to play it. Play/Pause stops a live station and plays it again "
       "from the live point. Song and show titles are announced as they change (you can turn this off in "
       "Settings).\n\n";
  t += "Favorites\n";
  t += "Add the playing station with Add to Favorites, or select a station in any list and choose Add to "
       "Favorites. In Favorites you can move stations up and down, rename them and remove them. Previous "
       "Favorite and Next Favorite step through them.\n\n";
  t += "Finding stations\n";
  t += "Search finds stations by name and narrows by country, state or region, genre and language. Near Me "
       "lists stations in your country and state (set them in Settings). Countries, Genres and Languages list "
       "everything with station counts; pick one to see its stations. HD Radio lists stations whose online "
       "streams carry an HD Radio channel, such as the extra HD2 and HD3 channels of US FM stations. For NOAA "
       "Weather Radio, search for NOAA, a city, a county or a call sign, or open Genres and choose Weather Radio. "
       "These are the live National Weather Service broadcasts, so when a warning goes out you hear its real "
       "alert tones. Volunteers put them online with their own weather radios, through WXRadio, GWES "
       "WeatherRadio, weatherUSA and their own servers, so many transmitters have more than one stream: the "
       "name says whose each extra one is. If the stream you are playing stops answering, Berry Burst Radio "
       "switches by itself to a backup stream of the same transmitter, the same broadcast for the same area, "
       "and tells you; a transmitter with only one stream keeps reconnecting to it. The stream you chose stays "
       "on the list and in your favorites, and Play, or choosing it again, goes back to it.\n\n";
  t += "Internet Radio\n";
  t += "The Internet Radio page lists stations made only for the internet, on no transmitter: the stations people "
       "run on laut.fm, SomaFM's channels, and streams from the Icecast directory (dir.xiph.org). Choose a genre, "
       "or All Internet Radio, to see its stations, those with the most listeners first. Broadcast stations, "
       "police and fire scanner feeds and weather radio are left out. Internet stations come and go, so Berry "
       "Burst Radio scans for them once a day while it's open: it adds new stations and follows a stream that "
       "moved to a new address. A station that isn't on the air stays on the list, however long it's down, in "
       "case it comes back: nothing is taken off. When a station you are playing stops, it reconnects and looks "
       "for its new address right away. A favorite that moves is updated. Settings, Station lists, turns the "
       "daily scan on or off and has Scan Now.\n\n";
  t += "Your own stations\n";
  t += "To listen to a station that isn't in the lists, such as your own internet radio station, choose Add Station "
       "by Address in the Station menu or on the Favorites page, and type or paste its stream address (for example "
       "http://radio.example.com:8000/live). A name is optional. Berry Burst Radio connects to it for a moment to "
       "check that it plays, then adds it to Favorites. If it can't reach the stream right now, it says why; press "
       "Add Station again to add it anyway.\n\n";
  t += "Recording\n";
  t += "Press Record on Now Playing, or choose Record in the Playback menu, to record the station you are "
       "listening to; press it again to stop. The recording is saved when you stop it, stop playing, change "
       "stations or quit, and Berry Burst Radio tells you where. In Settings, under Recording, choose what to "
       "record: what you hear, with the radio sound; the station without the radio sound; or the station's stream "
       "exactly as it is sent, saved without any conversion (an MP3, AAC or Ogg file). Choose the format for the first "
       "two: AAC in an .m4a file (small, and plays almost anywhere), FLAC (lossless, about half the size of WAV) "
       "or WAV (uncompressed, the largest). AAC quality goes from 96 to 192 kbps. Recordings are saved in the "
       "Berry Burst Radio folder in your Music folder, or in a folder you choose; Open Recordings Folder shows "
       "them. You can also choose to go on recording, in a new file, when you change stations. Split recordings by "
       "song (off unless you turn it on) saves each song in a file of its own, named after the song, in a folder for "
       "that recording; the next file starts when the new song is heard. It goes by the song titles the station "
       "sends, so a station that sends none is saved in one file, and a title that lasts less than 5 seconds, such "
       "as a quick jingle, goes with the song after it. Record only what you have the right to record.\n\n";
  t += "When a station moves\n";
  t += "If a stream drops, Berry Burst Radio reconnects by itself. If the station's address stops working, it looks "
       "the station up again in the directory: when the station moved to a new stream address, or was taken "
       "over or renamed, Berry Burst Radio switches to the new connection, tells you, and updates your favorites. "
       "Favorites are also checked each time Berry Burst Radio opens. A NOAA Weather Radio stream that stops "
       "answering switches to a backup stream of the same transmitter, if it has one, and your favorites keep "
       "the stream you chose.\n\n";
  t += "Radio Sound\n";
  t += "Choose a type of radio, then a brand, then a model: on Now Playing or on the Radio Sound page. The "
       "sound changes the moment you choose, so you can compare radios live. " +
       std::string(forMac ? "In each menu the arrow keys choose at once, so you can arrow through the radios and "
                            "listen, and Space opens the whole list."
                          : "Type of radio, Brand and Model are three lists: the arrow keys choose at once, so you "
                            "can arrow through the radios and listen, and Tab moves to the next list.") +
       " Choosing a type or a brand "
       "switches to the model you last used there, or to its first model. Brands are listed A to Z; "
       "\"Typical (no brand)\" holds radios typical of their time rather than one maker's model. Signal "
       "strength, on both pages, sets how well the station comes in. As on a real radio, a weaker signal fades in "
       "and out on its own: through a fade the radio's automatic volume control holds the station steady while "
       "the static rises, FM turns hissy and drops to mono, a scanner's squelch chatters, and HD Radio jumps "
       "back to analog. The other knobs, on the Radio Sound page, are Tone, Bass, "
       "Static, Drive (how hard the radio's amplifier is pushed), Room, and for battery radios, Battery. "
       "Reset to Factory Sound puts the radio back the way it was sold. Original Sound turns all of this "
       "off.\n\n";
  t += "Keys\n";
  for (auto& p : pages()) {
    if (!*p.key) continue;
    std::string key = std::string(p.key) == "," ? "comma" : p.key;
    t += std::string("  ") + p.title + ": " + mod + "+" + key + "\n";
  }
  for (auto& k : keyCommands()) {
    std::string key = forMac ? k.macKey : k.winKey;
    if (key.empty()) continue;
    if (forMac) {
      // spell the Mac symbols out for screen readers
      std::string spelled = key;
      size_t p;
      while ((p = spelled.find("\xE2\x8C\x98")) != std::string::npos) spelled.replace(p, 3, "Command+");
      while ((p = spelled.find("\xE2\x86\x91")) != std::string::npos) spelled.replace(p, 3, "Up Arrow");
      while ((p = spelled.find("\xE2\x86\x93")) != std::string::npos) spelled.replace(p, 3, "Down Arrow");
      key = spelled;
    }
    std::string title = k.title;
    if (std::string(k.id) == "favorite") title = "Add to or remove from Favorites";
    t += "  " + title + ": " + key + "\n";
  }
  t += "  In a station list: Return plays the station";
  t += forMac ? ", Delete removes a favorite.\n" : ", Delete removes a favorite.\n";
  t += "  Media keys (play/pause, stop, next, previous) work too.\n\n";
  t += "Settings\n";
  t += "Choose what happens when Berry Burst Radio opens, what is announced, the buffer length (longer rides out "
       "shaky connections), tuning sounds between stations, automatic reconnecting, your country and state for "
       "Near Me, the mains hum frequency of vintage radios (60 Hz in North America, 50 Hz in most other "
       "places), and how and where to record.\n\n";
  t += "Your favorites and settings are kept in ";
  t += forMac ? "~/Library/Application Support/Berry Burst Radio/library.json.\n" : "%APPDATA%\\Berry Burst Radio\\library.json.\n";
  return t;
}

std::string helpTextLinux() {
  std::string t = helpText(false);
  auto swap = [&t](const std::string& from, const std::string& to) {
    size_t p = t.find(from);
    if (p != std::string::npos) t.replace(p, from.size(), to);
  };
  swap("Press F6 to move between the sidebar, the page and the player bar.\n\n",
       "Press F6 to move between the sidebar, the page and the player bar, and Shift+F6 to go back. Every control "
       "has a name that Linda, Orca and other screen readers read, and what Berry Burst Radio announces (song "
       "titles, connection changes) goes to the screen reader. Without a screen reader, turn on \"Also speak "
       "announcements with Speech Dispatcher\" in Settings to hear them in your Speech Dispatcher voice.\n\n");
  swap("and how and where to record.\n\n",
       "and how and where to record. Show sound meters, under Now Playing, removes the signal bars, the signal line "
       "and the sound levels from Now Playing when you turn it off.\n\n");
  swap("%APPDATA%\\Berry Burst Radio\\library.json.\n", "~/.local/share/Berry Burst Radio/library.json.\n");
  return t;
}

// ---------------------------------------------------------------------------------------------

AppCore::AppCore() {}
AppCore::~AppCore() { shutdown(); }

bool AppCore::start(UiPoster poster, std::string& err) {
  if (started_) return true;
  poster_ = std::move(poster);
  platformInitNetworking();
  std::string dir = platformAppDataDir();
  makeDirs(dir);
  setLogPath(pathJoin(dir, "Berry Burst Radio.log"));
  logf("%s %s starting on %s", kAppName, kAppVersion, platformName().c_str());
  std::string lerr;
  if (!library_.load(dir, lerr)) pending_.push_back(lerr);
  setInternetScanFolder(dir);
  std::string cerr;
  if (!catalogLoadChanges(pathJoin(dir, "internet streams.json"), cerr)) logf("%s", cerr.c_str());
  // Nothing comes off the Internet Radio list for being down, however long: stations an earlier version took off
  // go back on it, and their favorites' notes go. Weather radio found among the internet streams stays off this
  // list: it has its own.
  if (int back = catalogRestoreRemoved(isWeatherRadioStream)) {
    logf("scanner: %d station%s taken off the Internet Radio list before %s back on it", back, back == 1 ? "" : "s",
         back == 1 ? "is" : "are");
    for (auto& f : library_.favorites)
      if (f.note.rfind("Stopped streaming; taken off the Internet Radio list", 0) == 0 && isInternetOnlyUuid(f.station.uuid) &&
          !catalogIsRemoved(f.station.uuid.substr(std::strlen(kCatalogUuidPrefix)))) {
        f.note.clear();
        library_.touch();
        markDirty();
      }
  }
  // The daily scan waits until the app has settled; never during the accessibility tests (they use the real
  // data folder, and their numbers must not change under them).
  bool testRun = std::getenv("WD_SMOKE_TEST") || std::getenv("WD_AX_TEST");
  nextAutoScanMs_ = testRun ? std::numeric_limits<int64_t>::max() : monoMs() + 30000;
  lastChangesSaveMs_ = monoMs();
  workers_.reset(new WorkerPool(3));
  player_.reset(new Player(&directory_));
  std::string perr;
  if (!player_->init(perr)) {
    err = "No sound device could be opened: " + perr;
    pending_.push_back(err + ".");
  }
  started_ = true;
  applySettings();
  current_ = library_.lastStation();
  if (library_.settings.checkFavoritesAtStart) checkFavorites();
  if (library_.settings.startup == Settings::AutoResume && canResume()) resumeLast();
  lastSaveMs_ = monoMs();
  return true;
}

void AppCore::shutdown() {
  if (!started_) return;
  started_ = false;
  stopInternetScan();
  if (catalogChangesDirty()) saveInternetChanges();
  library_.save();
  if (player_) player_->shutdown();
  workers_.reset();
}

void AppCore::runAsync(std::function<void()> work, std::function<void()> doneOnUi) {
  if (!workers_) return;
  UiPoster post = poster_;
  workers_->post([work, doneOnUi, post] {
    work();
    if (doneOnUi && post) post(doneOnUi);
  });
}

void AppCore::play(const Station& s) {
  if (s.empty()) return;
  current_ = s;
  library_.notePlayed(s);
  markDirty();
  pushDsp();  // the station's HD Radio channel, before its audio starts
  bool wasRecording = player_->recording();
  player_->play(s);  // a recording of the last station is saved
  if (wasRecording && library_.settings.recordKeepGoing) startRecording();
  if (!s.uuid.empty()) {
    std::string uuid = s.uuid;
    Directory* d = &directory_;
    runAsync([d, uuid] { d->countClick(uuid); }, nullptr);
  }
}

bool AppCore::canResume() const { return !library_.lastStation().empty(); }

void AppCore::resumeLast() {
  Station s = library_.lastStation();
  if (s.empty()) {
    pending_.push_back("There is no station to resume yet. Choose one from Popular Worldwide, Near Me or Search.");
    return;
  }
  play(s);
}

void AppCore::togglePlay() {
  if (player_->active()) {
    stop();
    pending_.push_back("Paused.");
    return;
  }
  if (!current_.empty())
    play(current_);
  else
    resumeLast();
}

void AppCore::stop() { player_->stop(); }

void AppCore::nextFavorite(int direction) {
  auto& favs = library_.favorites;
  if (favs.empty()) {
    pending_.push_back("You have no favorites yet. Add the playing station with Add to Favorites.");
    return;
  }
  int n = (int)favs.size();
  int idx = library_.findFavorite(currentStation());
  if (idx < 0) idx = library_.findFavorite(current_);  // on a weather stream's backup: the stream chosen
  int next = idx < 0 ? (direction > 0 ? 0 : n - 1) : ((idx + (direction > 0 ? 1 : -1)) % n + n) % n;
  play(favs[(size_t)next].station);
}

Station AppCore::currentStation() const {
  PlayerStatus st = player_->status();
  if (!st.station.empty()) return st.station;
  return current_;
}

bool AppCore::currentIsFavorite() const { return library_.isFavorite(currentStation()); }

void AppCore::toggleFavoriteCurrent() {
  Station s = currentStation();
  if (s.empty()) {
    pending_.push_back("Nothing is playing to add to Favorites.");
    return;
  }
  if (library_.isFavorite(s)) {
    removeFavorite(s);
  } else {
    addFavorite(s);
  }
}

void AppCore::addFavorite(const Station& s) {
  if (s.empty()) return;
  if (library_.isFavorite(s)) {
    pending_.push_back(s.name + " is already in Favorites.");
    return;
  }
  library_.addFavorite(s);
  library_.save();
  pending_.push_back("Added " + s.name + " to Favorites.");
}

void AppCore::removeFavorite(const Station& s) {
  std::string name = library_.displayName(s);
  if (library_.removeFavorite(s)) {
    library_.save();
    pending_.push_back("Removed " + name + " from Favorites.");
  }
}

void AppCore::setVolume(float v) {
  v = std::max(0.0f, std::min(1.0f, v));
  library_.settings.volume = v;
  player_->setVolume(v);
  markDirty();
}

void AppCore::nudgeVolume(float delta) {
  float v = std::round((library_.settings.volume + delta) * 20.0f) / 20.0f;
  setVolume(v);
  if (library_.settings.muted) {
    library_.settings.muted = false;
    player_->setMuted(false);
  }
  pending_.push_back(format("Volume %d percent.", (int)std::lround(library_.settings.volume * 100)));
}

void AppCore::toggleMute() {
  library_.settings.muted = !library_.settings.muted;
  player_->setMuted(library_.settings.muted);
  markDirty();
  pending_.push_back(library_.settings.muted ? "Muted." : "Sound on.");
}

// The HD Radio sub-channel of a station for the sound engine: HD2..HD8 have no analog program to fall
// back to, so an HD radio stays quiet until it locks on and mutes instead of blending to analog.
static int hdSubChannel(const Station& s) {
  std::string hd = s.hdChannel();
  if (hd.size() == 3 && hd[2] >= '2' && hd[2] <= '8') return hd[2] - '0';
  return 0;
}

void AppCore::pushDsp() {
  if (!player_) return;
  DspSettings d;
  d.hdChannel = hdSubChannel(current_);
  d.profileId = library_.settings.profileId;
  d.adj = adjustments();
  d.bypass = library_.settings.bypass;
  d.mainsHz = mainsHz();
  player_->setDsp(d);
}

// ---- the radio catalog for the Type of radio -> Brand -> Model menus ----

static bool noEra(const std::string& era) { return era.empty() || era == "-" || era == "\xE2\x80\x94"; }

std::string brandLabel(const RadioProfileInfo& p) {
  if (p.id == kOriginalProfileId) return "No radio";
  return p.brand.empty() ? std::string(kTypicalBrand) : p.brand;
}

std::string modelLabel(const RadioProfileInfo& p) {
  if (p.id == kOriginalProfileId) return "Original Sound";
  std::string m = p.model.empty() ? p.name : p.model;
  return noEra(p.era) ? m : m + " (" + p.era + ")";
}

std::string radioTitle(const RadioProfileInfo& p) {
  if (p.id == kOriginalProfileId) return "Original Sound (no radio)";
  return noEra(p.era) ? p.name : p.name + " (" + p.era + ")";
}

std::vector<std::string> radioTypes() {
  std::vector<std::string> out;
  for (auto& c : profileCategories())
    for (auto& p : radioProfiles())
      if (p.categoryId == c.id) {
        out.push_back(c.id);
        break;
      }
  return out;
}

std::vector<std::string> brandsOfType(const std::string& categoryId) {
  std::vector<std::string> out;
  for (auto& p : radioProfiles()) {
    if (p.categoryId != categoryId) continue;
    std::string b = brandLabel(p);
    if (std::find(out.begin(), out.end(), b) == out.end()) out.push_back(b);
  }
  std::stable_sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
    bool ta = a == kTypicalBrand, tb = b == kTypicalBrand;
    if (ta != tb) return tb;  // typical radios last
    return toLower(a) < toLower(b);
  });
  return out;
}

// Model numbers in the order people expect: "7-4612A" < "7-4612B" < "7-4613A", "TR-63" < "TR-610" (runs of
// digits compare as numbers; letters ignore case).
static bool modelNumberLess(const std::string& a, const std::string& b) {
  auto digit = [](char c) { return c >= '0' && c <= '9'; };
  size_t i = 0, j = 0;
  while (i < a.size() && j < b.size()) {
    if (digit(a[i]) && digit(b[j])) {
      size_t ie = i, je = j;
      while (ie < a.size() && digit(a[ie])) ++ie;
      while (je < b.size() && digit(b[je])) ++je;
      while (i + 1 < ie && a[i] == '0') ++i;  // leading zeros do not count
      while (j + 1 < je && b[j] == '0') ++j;
      if (ie - i != je - j) return ie - i < je - j;
      int c = a.compare(i, ie - i, b, j, je - j);
      if (c != 0) return c < 0;
      i = ie;
      j = je;
      continue;
    }
    char ca = (char)std::tolower((unsigned char)a[i]), cb = (char)std::tolower((unsigned char)b[j]);
    if (ca != cb) return ca < cb;
    ++i;
    ++j;
  }
  return a.size() - i < b.size() - j;
}

std::vector<size_t> modelsOf(const std::string& categoryId, const std::string& brand) {
  std::vector<size_t> out;
  const auto& profs = radioProfiles();
  for (size_t i = 0; i < profs.size(); ++i)
    if (profs[i].categoryId == categoryId && brandLabel(profs[i]) == brand) out.push_back(i);
  // A maker's radios go in model-number order; typical radios stay in time order.
  if (brand != kTypicalBrand) {
    auto model = [&](size_t k) -> const std::string& { return profs[k].model.empty() ? profs[k].name : profs[k].model; };
    std::stable_sort(out.begin(), out.end(), [&](size_t x, size_t y) { return modelNumberLess(model(x), model(y)); });
  }
  return out;
}

std::string signalStrengthWords(double percent) {
  int n = (int)std::lround(percent);
  const char* w = n >= 80 ? "strong signal" : n >= 55 ? "good signal" : n >= 30 ? "weak signal" : "barely there";
  return std::to_string(n) + " percent, " + w;
}

void AppCore::selectProfile(const std::string& id) {
  const RadioProfileInfo* p = findProfile(id);
  if (!p) return;
  lastInCategory_[p->categoryId] = id;
  lastInBrand_[p->categoryId + "\x1F" + brandLabel(*p)] = id;
  library_.settings.profileId = id;
  library_.settings.bypass = false;
  pushDsp();
  markDirty();
}

std::string AppCore::selectCategory(const std::string& categoryId) {
  const RadioProfileInfo* cur = findProfile(library_.settings.profileId);
  std::string pick;
  if (cur && cur->categoryId == categoryId) {
    pick = cur->id;  // already a radio of this kind
  } else {
    auto it = lastInCategory_.find(categoryId);
    const RadioProfileInfo* last = it == lastInCategory_.end() ? nullptr : findProfile(it->second);
    if (last && last->categoryId == categoryId) pick = last->id;
    for (size_t i = 0; pick.empty() && i < radioProfiles().size(); ++i)
      if (radioProfiles()[i].categoryId == categoryId) pick = radioProfiles()[i].id;
  }
  if (pick.empty()) return pick;
  if (pick != library_.settings.profileId || library_.settings.bypass) selectProfile(pick);
  return pick;
}

std::string AppCore::selectBrand(const std::string& categoryId, const std::string& brand) {
  const RadioProfileInfo* cur = findProfile(library_.settings.profileId);
  std::string pick;
  if (cur && cur->categoryId == categoryId && brandLabel(*cur) == brand) {
    pick = cur->id;  // already a model of this brand
  } else {
    auto it = lastInBrand_.find(categoryId + "\x1F" + brand);
    const RadioProfileInfo* last = it == lastInBrand_.end() ? nullptr : findProfile(it->second);
    if (last && last->categoryId == categoryId && brandLabel(*last) == brand) pick = last->id;
    if (pick.empty()) {
      std::vector<size_t> models = modelsOf(categoryId, brand);
      if (!models.empty()) pick = radioProfiles()[models.front()].id;
    }
  }
  if (pick.empty()) return pick;
  if (pick != library_.settings.profileId || library_.settings.bypass) selectProfile(pick);
  return pick;
}

void AppCore::setAdjustments(const Adjustments& a) {
  library_.setAdjustmentsFor(library_.settings.profileId, a);
  pushDsp();
  markDirty();
}

Adjustments AppCore::adjustments() const { return library_.adjustmentsFor(library_.settings.profileId); }

void AppCore::resetAdjustments() { setAdjustments(Adjustments()); }

void AppCore::toggleOriginalSound() {
  if (library_.settings.profileId == kOriginalProfileId) {
    library_.settings.bypass = false;
    pending_.push_back("This is already the original sound. Choose a radio on the Radio Sound page to compare.");
    return;
  }
  library_.settings.bypass = !library_.settings.bypass;
  pushDsp();
  markDirty();
  pending_.push_back(library_.settings.bypass ? "Original sound." : "Radio sound: " + profileSummary() + ".");
}

void AppCore::applySettings() {
  if (!player_) return;
  const Settings& s = library_.settings;
  player_->setVolume(s.volume);
  player_->setMuted(s.muted);
  player_->setBufferMs(s.bufferMs);
  player_->setAutoReconnect(s.autoReconnect);
  player_->setTuningSounds(s.tuningSounds);
  pushDsp();
  markDirty();
}

std::string AppCore::homeCountry() const {
  if (!library_.settings.homeCountry.empty()) return library_.settings.homeCountry;
  std::string c = platformCountryCode();
  return c.empty() ? std::string("US") : c;
}

int AppCore::mainsHz() const {
  if (library_.settings.mainsHz == 50 || library_.settings.mainsHz == 60) return library_.settings.mainsHz;
  static const char* sixty[] = {"US", "CA", "MX", "BR", "CO", "VE", "PE", "EC", "PH", "KR", "TW", "SA", "CU", "DO",
                                "PR", "GT", "HN", "NI", "CR", "PA", "SV", "BS", "BZ", "TT", "SR", "LR", "KY", "VI",
                                "GU", "AS", "MP", "PW", "FM", "MH", "HT", "AW", "BM", "GY", "MS", "KN", "LC"};
  std::string c = homeCountry();
  for (auto x : sixty)
    if (c == x) return 60;
  return 50;
}

std::string AppCore::profileSummary() const {
  const Settings& s = library_.settings;
  const RadioProfileInfo* p = findProfile(s.profileId);
  if (s.bypass || !p || p->id == kOriginalProfileId) return "Original sound";
  std::string out = p->name;
  if (!p->era.empty() && p->era != "\xE2\x80\x94" && p->era != "-") out = p->era + " " + out;
  return out + " (" + bandName(p->band) + ")";
}

// ---------------------------------------------------------------------------------------------
// Recording

std::string AppCore::defaultRecordingFolder() const { return pathJoin(platformMusicFolder(), kAppName); }

std::string AppCore::recordingFolder() const {
  const std::string& f = library_.settings.recordFolder;
  return f.empty() ? defaultRecordingFolder() : f;
}

std::string AppCore::recordingFolderWords(const std::string& folder) const {
  if (folder == defaultRecordingFolder()) return std::string("the ") + kAppName + " folder in Music";
  std::string name = fileNameOf(folder);
  if (name.empty()) return "the folder " + folder;
  return "the folder " + name;
}

bool AppCore::isRecording() const { return player_ && player_->recording(); }

void AppCore::toggleRecording() {
  if (isRecording()) stopRecording();
  else startRecording();
}

void AppCore::startRecording() {
  PlayerStatus st = player_->status();
  if (st.state == PlayState::Stopped || st.state == PlayState::Failed || st.station.empty()) {
    pending_.push_back("Play a station first, then press Record.");
    return;
  }
  const Settings& set = library_.settings;
  RecordOptions o;
  o.what = (RecordWhat)std::max(0, std::min(2, set.recordWhat));
  o.format = (RecordFormat)std::max(0, std::min(2, set.recordFormat));
  o.aacKbps = set.recordKbps;
  o.folder = recordingFolder();
  o.station = library_.displayName(st.station);
  if (o.station.empty()) o.station = "Recording";
  o.splitBySong = set.recordSplitBySong;
  o.baseName = recordingBaseName(o.station, unixSeconds(), o.splitBySong ? 60 : 110);
  std::string err;
  if (!player_->startRecording(o, err)) {
    pending_.push_back("Couldn't start recording: " + err + ".");
    return;
  }
  pending_.push_back("Recording " + o.station + (o.splitBySong ? ", a file for each song." : "."));
}

void AppCore::stopRecording() {
  if (!isRecording()) return;
  player_->stopRecording();  // "Saved the recording..." follows once the file is closed
}

void AppCore::openRecordingsFolder() {
  std::string f = recordingFolder();
  if (!platformOpenFolder(f)) pending_.push_back("Couldn't open the folder " + f + ".");
}

std::string AppCore::recordingStatusText() const {
  if (!isRecording()) return "";
  RecordingStatus r = player_->recordingStatus();
  std::string t = "Recording: " + durationWords(r.seconds) + ", " + sizeWords(r.bytes);
  if (r.options.splitBySong && r.files > 1) t += format(", in %d files", r.files);
  return t + ".";
}

// ---------------------------------------------------------------------------------------------
// A station added by its stream address

namespace {

// Names a stream server gives itself when nobody set one.
bool genericStreamName(const std::string& name) {
  std::string n = toLower(cleanText(name));
  static const char* generic[] = {"", "unnamed server", "unnamed", "no name", "noname", "stream", "icecast",
                                  "shoutcast", "shoutcast server", "shoutcast d.n.a.s.", "this is my server name",
                                  "my station name", "my radio", "radio", "live", "default", "autodj", "untitled",
                                  "station", "unknown", "n/a", "-", "my stream", "stream name"};
  for (auto g : generic)
    if (n == g) return true;
  return n.compare(0, 8, "unnamed ") == 0;
}

std::string hostOf(const std::string& url) {
  size_t sep = url.find("://");
  std::string rest = sep == std::string::npos ? url : url.substr(sep + 3);
  rest = rest.substr(0, rest.find_first_of("/?#"));
  size_t at = rest.rfind('@');
  if (at != std::string::npos) rest = rest.substr(at + 1);
  if (!rest.empty() && rest[0] == '[') {
    size_t close = rest.find(']');
    rest = close == std::string::npos ? rest : rest.substr(1, close - 1);
  } else {
    rest = rest.substr(0, rest.find(':'));
  }
  if (toLower(rest).compare(0, 4, "www.") == 0) rest = rest.substr(4);
  return rest;
}

}  // namespace

void AppCore::checkStreamAddress(const std::string& typed, const std::string& name,
                                 std::function<void(const AddressCheck&)> done) {
  auto res = std::make_shared<AddressCheck>();
  std::string url;
  if (!normalizeStreamAddress(typed, url, res->error)) {
    if (done) done(*res);
    return;
  }
  std::string userName = cleanText(name);
  res->station.url = url;
  res->station.name = userName.empty() ? hostOf(url) : userName;
  runAsync(
      [res, url, userName] {
        Station& st = res->station;
        std::atomic<bool> cancel{false};
        StreamSource src;
        std::string err;
        if (!src.open(url, "", &cancel, err)) {
          res->error = "Couldn't reach the stream: " + (err.empty() ? std::string("it didn't answer") : err) + ".";
          return;
        }
        if (userName.empty() && !genericStreamName(src.icyName())) st.name = cleanText(src.icyName());
        st.hls = src.isHls();
        if (!st.hls && src.finalUrl() != url) st.urlResolved = src.finalUrl();
        st.bitrate = src.icyBitrate() > 0 && src.icyBitrate() < 2000 ? src.icyBitrate() : 0;
        st.tags = toLower(cleanText(src.icyGenre()));
        std::string site = cleanText(src.icyUrl());
        if (toLower(site).compare(0, 7, "http://") == 0 || toLower(site).compare(0, 8, "https://") == 0)
          st.homepage = site;
        // make sure its sound can be played: decode about a second of it
        auto dec = createDecoder(src.codec());
        if (!dec || !dec->open(src.codec(), err)) {
          res->error = "The stream answered, but its sound isn't MP3, AAC or Ogg Vorbis, so it can't be played here.";
          return;
        }
        double secs = 0;
        int rate = 0;
        std::vector<uint8_t> buf(16384);
        int64_t until = monoMs() + 12000;
        while (secs < 1.0 && monoMs() < until) {
          bool disc = false;
          int n = src.read(buf.data(), (int)buf.size(), disc);
          if (n <= 0) {
            err = src.error();
            break;
          }
          std::string derr;
          if (!dec->feed(buf.data(), (size_t)n, [&](const PcmBlock& b) {
                if (b.sampleRate > 0) {
                  secs += (double)b.frames / b.sampleRate;
                  rate = b.sampleRate;
                }
              }, derr)) {
            err = derr;
            break;
          }
        }
        if (secs < 0.25) {
          res->error = "The stream answered but sent no sound it could play" + (err.empty() ? std::string() : " (" + err + ")") + ".";
          return;
        }
        std::string fmt = dec->formatName();
        st.codec = fmt.find("HE") != std::string::npos ? "AAC+" : codecLabel(src.codec());
        (void)rate;
        res->ok = true;
      },
      [res, done] {
        if (done) done(*res);
      });
}

void AppCore::addStationByAddress(const Station& s, bool andPlay) {
  if (s.empty()) return;
  if (library_.isFavorite(s)) {
    pending_.push_back(library_.displayName(s) + " is already in Favorites.");
  } else {
    library_.addFavorite(s);
    if (!library_.favorites.empty()) library_.favorites.back().note = "Added by you on " + isoDate(unixSeconds());
    library_.save();
    pending_.push_back("Added " + s.name + " to Favorites.");
  }
  if (andPlay) play(s);
}

std::string AppCore::describeNowPlaying() const {
  PlayerStatus st = player_->status();
  std::string out;
  if (st.state == PlayState::Stopped) {
    if (!current_.empty())
      out = "Stopped. Last station: " + library_.displayName(current_) + ".";
    else
      out = "Nothing is playing.";
  } else {
    std::string name = library_.displayName(st.station);
    switch (st.state) {
      case PlayState::Playing: out = "Playing " + name + "."; break;
      case PlayState::Buffering: out = "Buffering " + name + "."; break;
      case PlayState::Connecting: out = "Connecting to " + name + "."; break;
      case PlayState::Reconnecting: out = st.message; break;
      case PlayState::Failed: out = st.message; break;
      default: break;
    }
    if (!st.title.empty()) out += " Now playing: " + st.title + ".";
    std::string loc = st.station.location();
    if (!loc.empty()) out += " " + loc + ".";
    std::string q = st.streamInfo.empty() ? st.station.quality() : st.streamInfo;
    if (!q.empty()) out += " " + q + ".";
  }
  out += " Sound: " + profileSummary() + ".";
  out += format(" Volume %d percent%s.", (int)std::lround(library_.settings.volume * 100), library_.settings.muted ? ", muted" : "");
  if (isRecording()) {
    RecordingStatus r = player_->recordingStatus();
    out += " Recording, " + durationWords(r.seconds) + " so far";
    if (r.options.splitBySong && r.files > 1) out += format(", in %d files", r.files);
    out += ".";
  }
  return out;
}

void AppCore::say(std::vector<std::string>& out, const std::string& text, bool isTitle) {
  if (text.empty()) return;
  if (isTitle && !library_.settings.announceTitles) return;
  if (!isTitle && !library_.settings.announceStatus) return;
  out.push_back(text);
}

std::vector<std::string> AppCore::tick() {
  std::vector<std::string> out;
  if (!started_) return out;
  // The daily scan of internet-only streams: looked at half a minute after opening, then every three hours.
  if (monoMs() >= nextAutoScanMs_) {
    nextAutoScanMs_ = monoMs() + 3 * 3600 * 1000LL;
    if (library_.settings.scanInternetStreams && !internetScanRunning() &&
        unixSeconds() - catalogScanInfo().lastScan >= 20 * 3600)
      startInternetScan(false);
  }
  if (monoMs() - lastChangesSaveMs_ > 15000 && catalogChangesDirty()) saveInternetChanges();
  out.swap(pending_);
  PlayerEvent e;
  while (player_->popEvent(e)) {
    switch (e.kind) {
      case PlayerEventKind::StateChanged: say(out, e.text, false); break;
      case PlayerEventKind::BackupStream:
        // A weather stream's backup, while the stream chosen isn't answering. The one chosen stays as it was: on
        // the list, in favorites and recents, and what Play starts with again.
        if (!e.text.empty()) out.push_back(e.text);
        break;
      case PlayerEventKind::TitleChanged: say(out, e.text, true); break;
      case PlayerEventKind::Error: out.push_back(e.text); break;
      case PlayerEventKind::RecordingFinished: {
        const RecordingStatus& r = e.recording;
        std::string station = r.options.station.empty() ? std::string("the station") : r.options.station;
        std::string where = recordingFolderWords(r.options.folder);
        if (!r.folder.empty()) {  // split by song: "in 5 files, one for each song, in its own folder in ..."
          std::string files = r.files == 1 ? std::string(", in 1 file (the station sent no new song title)")
                                           : format(", in %d files, one for each song", r.files);
          where = "its own folder in " + where;
          station += files;
        }
        if (r.path.empty()) {
          out.push_back("Nothing was recorded: " + (r.error.empty() ? std::string("no sound came in") : r.error) + ".");
        } else if (!r.error.empty()) {
          out.push_back("The recording stopped: " + r.error + ". The part recorded so far was kept: " +
                        durationWords(r.seconds) + " of " + station + ", in " + where + ".");
        } else {
          out.push_back("Saved the recording: " + durationWords(r.seconds) + " of " + station + ", in " + where + ".");
        }
        break;
      }
      case PlayerEventKind::StationMoved:
      case PlayerEventKind::StationReplaced: {
        std::string note = e.kind == PlayerEventKind::StationMoved
                               ? "Moved to a new stream address on " + isoDate(unixSeconds())
                               : "Now listed as " + e.station.name + " since " + isoDate(unixSeconds());
        library_.applyStationUpdate(e.oldKey, e.station, note);
        if (current_.key() == e.oldKey || (!e.station.uuid.empty() && current_.uuid == e.station.uuid)) {
          current_ = e.station;
          pushDsp();  // a new name can mean a different HD Radio channel
        }
        library_.save();
        out.push_back(e.text);
        break;
      }
    }
  }
  if (dirty_ && monoMs() - lastSaveMs_ > 5000) {
    library_.save();
    dirty_ = false;
    lastSaveMs_ = monoMs();
  }
  return out;
}

// ---------------------------------------------------------------------------------------------
// internet-only stations

struct AppCore::ScanJob {
  std::atomic<bool> cancel{false};
  std::atomic<bool> done{false};
  mutable std::mutex m;
  std::string progress;
  ScanReport report;
};

void AppCore::startInternetScan(bool announce) {
  if (!started_) return;
  if (scanJob_ && !scanJob_->done.load()) {
    if (announce) pending_.push_back("The internet stream scan is already running.");
    return;
  }
  if (scanThread_.joinable()) scanThread_.join();
  auto job = std::make_shared<ScanJob>();
  scanJob_ = job;
  ScanOptions opt;
  // The Icecast directory's list is large: by itself once a week, with Scan Now once a day at most.
  int64_t sinceIcecast = unixSeconds() - catalogScanInfo().lastIcecast;
  opt.icecastList = sinceIcecast >= (announce ? 20 * 3600 : 6 * 24 * 3600);
  if (announce) pending_.push_back("Scanning internet streams. It takes a few minutes; Settings shows how it's going.");
  UiPoster post = poster_;
  scanThread_ = std::thread([this, job, opt, post, announce] {
    ScanReport r;
    wd::scanInternetStreams(opt, r, job->cancel, [job](const std::string& p) {
      std::lock_guard<std::mutex> lk(job->m);
      job->progress = p;
    });
    {
      std::lock_guard<std::mutex> lk(job->m);
      job->report = r;
    }
    job->done.store(true);
    if (post && !job->cancel.load()) post([this, job, announce] { finishInternetScan(job, announce); });
  });
}

bool AppCore::internetScanRunning() const { return scanJob_ && !scanJob_->done.load(); }

void AppCore::stopInternetScan() {
  if (!scanJob_) return;
  scanJob_->cancel.store(true);
  if (!scanThread_.joinable()) return;
  // A request in flight can take a while to give up: wait a little, then let it finish on its own.
  for (int i = 0; i < 60 && !scanJob_->done.load(); ++i) sleepMs(50);
  if (scanJob_->done.load()) scanThread_.join();
  else scanThread_.detach();
}

void AppCore::saveInternetChanges() {
  std::string e;
  if (!catalogSaveChanges(pathJoin(platformAppDataDir(), "internet streams.json"), e)) logf("scanner: %s", e.c_str());
  lastChangesSaveMs_ = monoMs();
}

static std::string whenWords(int64_t unixSec) {
  std::string day = isoDate(unixSec) == isoDate(unixSeconds()) ? "today"
                    : isoDate(unixSec) == isoDate(unixSeconds() - 86400) ? "yesterday"
                                                                          : "on " + localTimeText(unixSec, "%B %d");
  std::string t = localTimeText(unixSec, "%I:%M %p");
  if (!t.empty() && t[0] == '0') t.erase(0, 1);
  size_t z = day.find(" 0");
  if (z != std::string::npos && z + 2 < day.size() && day[z + 2] >= '1' && day[z + 2] <= '9') day.erase(z + 1, 1);
  return day + " at " + t;
}

std::string AppCore::internetScanStatus() const {
  std::string n = std::to_string(catalogInternetCount());
  for (int i = int(n.size()) - 3; i > 0; i -= 3) n.insert(size_t(i), ",");
  std::string s = n + " internet-only stations on the list.";
  if (scanJob_ && !scanJob_->done.load()) {
    std::lock_guard<std::mutex> lk(scanJob_->m);
    return s + " Scanning now: " + (scanJob_->progress.empty() ? std::string("starting...") : scanJob_->progress);
  }
  CatalogScanInfo info = catalogScanInfo();
  if (info.lastScan > 0) s += " Last scan " + whenWords(info.lastScan) + ". " + info.lastReport;
  else s += " Not scanned yet.";
  CatalogChangeCounts c = catalogChangeCounts();
  if (c.found || c.moved) s += format(" Since this version's list was made: %d added, %d moved.", c.found, c.moved);
  return s;
}

void AppCore::finishInternetScan(const std::shared_ptr<ScanJob>& job, bool announce) {
  if (!started_) return;
  ScanReport r;
  {
    std::lock_guard<std::mutex> lk(job->m);
    r = job->report;
  }
  if (r.anyAnswered) {
    CatalogScanInfo info = catalogScanInfo();
    info.lastScan = unixSeconds();
    info.lastReport = r.summary();
    catalogSetScanInfo(info);
  }
  saveInternetChanges();
  // Favorites follow a stream that moved.
  std::string today = isoDate(unixSeconds());
  std::vector<std::string> changes;
  std::vector<std::pair<std::string, Station>> moves;
  for (auto& id : r.movedIds) {
    std::string uuid = std::string(kCatalogUuidPrefix) + id;
    for (auto& f : library_.favorites) {
      Station nw;
      if (f.station.uuid == uuid && catalogStation(uuid, nw)) {
        moves.push_back({f.station.key(), nw});
        changes.push_back(f.station.name + " moved to a new stream address");
      }
    }
  }
  for (auto& m : moves) library_.applyStationUpdate(m.first, m.second, "Moved to a new stream address on " + today);
  if (!moves.empty() || !changes.empty()) {
    library_.touch();
    library_.save();
  }
  if (announce) {
    pending_.push_back("Internet stream scan finished. " + r.summary());
  }
  if (!changes.empty() && (announce || library_.settings.announceStatus)) {
    std::string msg = changes.size() == 1 ? "A favorite changed: " : format("%d favorites changed: ", (int)changes.size());
    pending_.push_back(msg + join(changes, "; ") + ".");
  }
}

void AppCore::checkFavorites() {
  std::vector<Station> favs;
  for (auto& f : library_.favorites)
    if (!f.station.uuid.empty()) favs.push_back(f.station);
  if (favs.empty()) return;
  struct Result {
    std::vector<Station> found;
    std::vector<std::pair<std::string, Station>> replacements;  // old key -> new station
    bool ok = false;
  };
  auto res = std::make_shared<Result>();
  Directory* d = &directory_;
  runAsync(
      [d, favs, res] {
        std::vector<std::string> ids;
        for (auto& s : favs) ids.push_back(s.uuid);
        std::string err;
        res->ok = d->byUuids(ids, res->found, err);
        if (!res->ok) return;
        int lookups = 0;
        for (auto& s : favs) {
          bool present = false;
          for (auto& f : res->found)
            if (f.uuid == s.uuid) present = true;
          if (!present && lookups < 5) {
            ++lookups;
            Station rep;
            if (d->findReplacement(s, rep, err)) res->replacements.push_back({s.key(), rep});
          }
        }
      },
      [this, res] {
        if (!res->ok || !started_) return;
        auto simplify = [](const std::string& s) {
          std::string o;
          for (char c : toLower(s))
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (unsigned char)c >= 0x80) o += c;
          return o;
        };
        std::vector<std::string> changes;
        std::string today = isoDate(unixSeconds());
        for (auto& f : res->found) {
          int i = -1;
          for (size_t k = 0; k < library_.favorites.size(); ++k)
            if (library_.favorites[k].station.uuid == f.uuid) i = (int)k;
          if (i < 0) continue;
          Station old = library_.favorites[(size_t)i].station;
          bool renamed = simplify(old.name) != simplify(f.name);
          bool moved = old.url != f.url || old.urlResolved != f.urlResolved;
          if (renamed) {
            library_.applyStationUpdate(old.key(), f, "Now listed as " + f.name + " (was " + old.name + ") since " + today);
            changes.push_back(old.name + " is now " + f.name);
          } else if (moved) {
            library_.applyStationUpdate(old.key(), f, "Moved to a new stream address on " + today);
            changes.push_back(old.name + " moved to a new stream address");
          } else {
            // refresh details quietly (logo, tags, bitrate)
            Station merged = f;
            library_.favorites[(size_t)i].station = merged;
          }
        }
        for (auto& r : res->replacements) {
          library_.applyStationUpdate(r.first, r.second, "Found under a new listing on " + today);
          changes.push_back(r.second.name + " has a new listing");
        }
        library_.touch();
        library_.save();
        if (!changes.empty() && library_.settings.announceStatus) {
          std::string msg = changes.size() == 1 ? "A favorite was updated: " : format("%d favorites were updated: ", (int)changes.size());
          msg += join(changes, "; ") + ".";
          pending_.push_back(msg);
        }
      });
}

}  // namespace wd
