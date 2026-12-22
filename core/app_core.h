// Everything the two user interfaces share: library, directory, player, commands, announcements.
// The Mac (AppKit) and Windows (Win32) front ends call these from their UI thread.
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "common.h"
#include "directory.h"
#include "library.h"
#include "player.h"

namespace wd {

// The radio catalog as the Type of radio -> Brand -> Model menus show it (Mac and Windows share these).
constexpr const char* kTypicalBrand = "Typical (no brand)";  // radios of their era, not one maker's model
std::string brandLabel(const RadioProfileInfo& p);  // "General Electric", kTypicalBrand, or "No radio"
std::string modelLabel(const RadioProfileInfo& p);  // "7-4612A (1990s)", or "Original Sound"
std::string radioTitle(const RadioProfileInfo& p);  // "GE 7-4612A (1990s)": headings and announcements
std::vector<std::string> radioTypes();               // category ids that have radios, in display order
std::vector<std::string> brandsOfType(const std::string& categoryId);  // A to Z, typical radios last
std::vector<size_t> modelsOf(const std::string& categoryId, const std::string& brand);  // radioProfiles() indexes
std::string signalStrengthWords(double percent);     // "85 percent, strong signal"

// Pages of the window, in sidebar order. Ids are stable (saved in settings.lastPage).
struct PageInfo {
  const char* id;
  const char* group;   // sidebar group heading: "Listen", "Discover", "Sound", "App"
  const char* title;   // "Now Playing"
  const char* key;     // shortcut digit/letter used with Command (Mac) / Ctrl (Windows), "" if none
};
const std::vector<PageInfo>& pages();

// Keyboard commands, shared so both versions and the help text agree.
struct KeyCommand {
  const char* id;
  const char* title;   // menu title
  const char* macKey;  // "⌘P"
  const char* winKey;  // "Ctrl+P"
};
const std::vector<KeyCommand>& keyCommands();
std::string helpText(bool forMac);  // plain text, headings on their own lines
std::string helpTextLinux();        // the same for the Linux version (Ctrl keys, F6, Linda and Orca)

class AppCore {
 public:
  AppCore();
  ~AppCore();
  // Call once from the UI thread. poster must run a function on the UI thread later.
  bool start(UiPoster poster, std::string& err);
  void shutdown();  // saves the library, stops audio and workers

  Library& library() { return library_; }
  Directory& directory() { return directory_; }
  Player& player() { return *player_; }

  // ---- commands (UI thread) ----
  void play(const Station& s);      // plays it, remembers it in Recently Played
  bool canResume() const;           // there is a last station
  void resumeLast();
  void togglePlay();                // pause (stop) / play again; nothing loaded -> resume last station
  void stop();
  void nextFavorite(int direction); // +1 / -1, wraps around
  Station currentStation() const;   // playing or last loaded station (may be empty)
  bool currentIsFavorite() const;
  void toggleFavoriteCurrent();
  void addFavorite(const Station& s);
  void removeFavorite(const Station& s);
  void setVolume(float v);
  void nudgeVolume(float delta);    // +-0.05 per key press
  void toggleMute();
  void selectProfile(const std::string& id);
  // Choosing a type of radio switches to the radio last used in that type (this session), else the
  // kind's first radio. Returns the profile now in use, or "" when the kind is unknown.
  std::string selectCategory(const std::string& categoryId);
  // Choosing a brand switches to the model last used for that brand in that type (this session), else the
  // brand's first model. Returns the profile now in use, or "" when there is no such brand.
  std::string selectBrand(const std::string& categoryId, const std::string& brand);
  void setAdjustments(const Adjustments& a);  // for the current profile
  Adjustments adjustments() const;
  void resetAdjustments();
  void toggleOriginalSound();
  void applySettings();             // after the Settings page changed library().settings
  std::string homeCountry() const;  // settings or system region, "US" fallback
  int mainsHz() const;

  // ---- recording (Settings, Recording says how) ----
  void toggleRecording();                // Record / Stop Recording (⌘R / Ctrl+R)
  void startRecording();
  void stopRecording();
  bool isRecording() const;
  std::string recordingFolder() const;   // the folder chosen in Settings, else the Berry Burst Radio folder in Music
  std::string defaultRecordingFolder() const;
  std::string recordingFolderWords(const std::string& folder) const;  // "the Berry Burst Radio folder in Music"
  void openRecordingsFolder();
  std::string recordingStatusText() const;  // "Recording: 3 minutes 12 seconds, 4.5 MB." or ""

  // ---- a station added by its stream address (⌘N / Ctrl+N) ----
  struct AddressCheck {
    bool ok = false;        // the stream answered and its sound could be decoded
    Station station;        // ready to add (also when !ok: the address and name as typed)
    std::string error;      // why not, in words
  };
  // Connects to the address for a moment on a worker and calls done on the UI thread. A bad address is
  // reported at once (done runs before this returns).
  void checkStreamAddress(const std::string& typed, const std::string& name,
                          std::function<void(const AddressCheck&)> done);
  // Adds it to Favorites (noting it was added by hand) and plays it when andPlay; announces what happened.
  void addStationByAddress(const Station& s, bool andPlay);

  // ---- internet-only stations (the Internet Radio page) ----
  // Scans laut.fm, SomaFM and the Icecast directory on a thread of its own: adds new stations and follows streams
  // that moved (nothing comes off the list for being down). By itself once a day while the app is
  // open (Settings, Station lists), or now with Scan Now (announce: says that it started and what it found).
  void startInternetScan(bool announce);
  bool internetScanRunning() const;
  std::string internetScanStatus() const;  // for Settings: what the last scan did, or how this one is going

  std::string describeNowPlaying() const;  // for "What's playing" (⌘I / Ctrl+I)
  std::string profileSummary() const;      // "1972 Flip-Number Clock Radio (FM mono)"

  // ---- background work ----
  void runAsync(std::function<void()> work, std::function<void()> doneOnUi);

  // ---- UI timer, about 4 times a second ----
  // Handles player events (updates favorites when stations move) and returns sentences to announce.
  std::vector<std::string> tick();

 private:
  void say(std::vector<std::string>& out, const std::string& text, bool isTitle);
  void checkFavorites();
  struct ScanJob;
  void finishInternetScan(const std::shared_ptr<ScanJob>& job, bool announce);
  void stopInternetScan();
  void saveInternetChanges();
  std::shared_ptr<ScanJob> scanJob_;
  std::thread scanThread_;
  int64_t nextAutoScanMs_ = 0;
  int64_t lastChangesSaveMs_ = 0;
  void pushDsp();
  Library library_;
  Directory directory_;
  std::unique_ptr<Player> player_;
  std::unique_ptr<WorkerPool> workers_;
  UiPoster poster_;
  void markDirty() { dirty_ = true; }
  Station current_;
  std::vector<std::string> pending_;  // announcements from async work
  std::map<std::string, std::string> lastInCategory_;  // type of radio -> radio last chosen in it
  std::map<std::string, std::string> lastInBrand_;     // type + "\x1F" + brand -> model last chosen
  bool started_ = false;
  bool dirty_ = false;
  int64_t lastSaveMs_ = 0;
};

}  // namespace wd
