// The user's favorites, recently played stations and settings, saved as library.json in the
// app data folder. Used on the UI thread only.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "radio_dsp.h"
#include "station.h"

namespace wd {

struct Favorite {
  Station station;
  std::string customName;  // the user's own name for it, "" = station name
  int64_t added = 0;       // unix seconds
  std::string note;        // e.g. "Moved to a new stream address on 2026-12-11"
  std::string displayName() const { return customName.empty() ? station.name : customName; }
};

struct Settings {
  float volume = 0.8f;
  bool muted = false;
  std::string profileId = kOriginalProfileId;
  bool bypass = false;  // "Original sound" switch
  std::vector<std::pair<std::string, Adjustments>> adjustments;  // per profile, only changed ones
  enum Startup { ShowResume = 0, AutoResume = 1 };
  int startup = ShowResume;
  bool announceTitles = true;   // speak song/show changes through the screen reader
  bool announceStatus = true;   // speak connecting / reconnecting / station moved
  bool tuningSounds = true;
  int bufferMs = 3000;
  bool autoReconnect = true;    // reconnect and follow stations that move or are taken over
  bool checkFavoritesAtStart = true;
  bool scanInternetStreams = true;  // the daily scan of internet-only streams (the Internet Radio page)
  std::string homeCountry;      // "US"; "" = from the system region
  std::string homeState;        // directory state name; "" = whole country
  int mainsHz = 0;              // 0 = automatic from the home country, else 50 / 60
  bool hideBroken = true;
  bool playableOnly = true;
  // Recording (recorder.h)
  int recordWhat = 0;           // 0 what you hear, 1 the station without the radio sound, 2 the stream as sent
  int recordFormat = 0;         // 0 AAC (.m4a), 1 FLAC, 2 WAV
  int recordKbps = 192;         // AAC quality: 96, 128, 160 or 192
  std::string recordFolder;     // "" = the Berry Burst Radio folder in Music
  bool recordKeepGoing = false; // after a station change, go on recording the new station in a new file
  bool recordSplitBySong = false;  // a file for each song, named after it, in a folder of the recording's own
  int theme = 0;                // Windows only: 0 follow Windows, 1 light, 2 dark
  bool showMeters = false;      // Linux: the signal and sound level meters on Now Playing (off, the default: none)
  bool speakAloud = false;      // Linux only: also speak announcements with Speech Dispatcher (no screen reader)
  std::string windowFrame;      // platform-specific text
  std::string lastPage;         // page id to reopen
};

class Library {
 public:
  bool load(const std::string& dir, std::string& err);  // a missing file is a fresh start, not an error
  bool save();
  std::string path() const { return path_; }

  std::vector<Favorite> favorites;
  std::vector<Station> recents;  // most recent first, at most 50
  Settings settings;

  uint64_t version() const { return version_; }  // bumps on every favorites/recents change
  void touch() { ++version_; }

  int findFavorite(const Station& s) const;  // index or -1 (same uuid, else same url)
  bool isFavorite(const Station& s) const { return findFavorite(s) >= 0; }
  void addFavorite(const Station& s);
  bool removeFavorite(const Station& s);
  void moveFavorite(int index, int delta);
  void renameFavorite(int index, const std::string& name);
  void notePlayed(const Station& s);
  Station lastStation() const;
  std::string displayName(const Station& s) const;
  // A station was found at a new address or under a new directory entry: update favorites and recents.
  bool applyStationUpdate(const std::string& oldKey, const Station& updated, const std::string& note);
  Adjustments adjustmentsFor(const std::string& profileId) const;
  void setAdjustmentsFor(const std::string& profileId, const Adjustments& a);

 private:
  std::string path_;
  uint64_t version_ = 1;
};

}  // namespace wd
