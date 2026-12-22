// The internet stream scanner: keeps the internet-only stations (the Internet Radio page) current, as the
// app's own list (catalog.h) shows them.
//  - laut.fm: one small download of its public API's listener counts shows which stations are on the air. A
//    station that isn't there is looked up on its own: at a new stream address, it's moved there. A station
//    people are listening to that isn't on the list yet is added (its details fetched 50 at a time).
//  - SomaFM: its channel list. A new channel is added, and a channel's new playlist address replaces the old one.
//  - The Icecast directory (dir.xiph.org): its whole list, about 9 MB, so at most once a week. A stream the
//    directory lists is on the air. For one it doesn't list, the directory is searched for the same station
//    under a new address. New streams in the directory are added (up to a limit each time), each tried first.
// Nothing comes off the list for being down, however long: a station that isn't on the air stays, in case it
// comes back (the report counts them). Requests go one at a time with pauses between them; a source whose answer
// looks wrong (far too few stations) is left alone that time. Weather radio streams are never scanned (they
// aren't internet-only; WXRadio's terms allow direct listening only). All calls block: run them on a worker
// thread.
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "station.h"

namespace wd {

// Where the scanner keeps its copy of the Icecast directory's addresses (default: the app's data folder).
void setInternetScanFolder(const std::string& dir);
std::string internetScanFolder();

struct ScanOptions {
  bool icecastList = true;   // download the Icecast directory's list this time
  int maxLookups = 300;      // single-station lookups at a source
  int maxProbes = 120;       // streams tried
  int maxNewLautfm = 1000;   // stations added at most, per source
  int maxNewIcecast = 100;
};

struct ScanReport {
  int checked = 0;  // internet streams looked at
  int added = 0, moved = 0, restored = 0;
  int offAir = 0;   // not on the air this time (gone from its source's list, or not answering): they stay
  std::vector<std::string> movedIds;  // the list's ids ("lautfm-80s")
  std::vector<std::string> unanswered;           // sources that didn't answer ("laut.fm")
  bool anyAnswered = false;
  bool cancelled = false;
  // "Checked 14,321 internet streams: added 12 new stations and moved 3 to new addresses. 5 that weren't on the
  // air this time stay on the list."
  std::string summary() const;
};

bool scanInternetStreams(const ScanOptions& opt, ScanReport& r, const std::atomic<bool>& cancel,
                         const std::function<void(const std::string&)>& progress);

// One internet-only station whose stream stopped (the player asks). true: out is the station at its new
// address (the list now has it there). false: no new address (or no answer). Nothing comes off the list for being
// down: one that's down now may be back in a minute, or in a few days.
bool relinkInternetStream(const Station& st, Station& out, std::string& err);

// Weather radio, by its address (its server, an /NWR/ folder or an NWR call sign as the stream's name): never
// scanned or tried, and never on the Internet Radio list. It has its own list.
bool isWeatherRadioStream(const std::string& url);

// ---- the pieces, also for the self-test ----
struct LautfmStation {
  std::string name, title, url, page, image, location;
  std::vector<std::string> genres;
  bool active = true;
};
bool parseLautfmStations(const std::string& json, std::vector<LautfmStation>& out);  // an array or one object
bool parseLautfmListeners(const std::string& json, std::map<std::string, int>& out);
struct SomaChannel {
  std::string id, title, genre, image, description;
  std::vector<std::string> playlists;  // best first: MP3 at the highest quality, then AAC
  int listeners = 0;
};
bool parseSomaChannels(const std::string& json, std::vector<SomaChannel>& out);
struct IcecastEntry {
  std::string name, url, type, genre;
  int bitrate = 0;
};
bool parseIcecastDirectory(const std::string& xml, std::vector<IcecastEntry>& out);
// Not a broadcast station (call letters, a frequency, FM/AM), a scanner or radio-service feed, a weather
// stream or an encoder's default name: a station made for the internet.
bool looksInternetOnly(const std::string& name, const std::string& genre);
// Genre words -> the app's genre tags ("80er" -> "80s", "Hip-Hop" -> "hip hop"). Free text (the Icecast
// directory) keeps only words that are genres.
std::string genreTags(const std::vector<std::string>& words, bool freeText);
// Tries a stream for a moment: true when it answers with MP3, AAC or Ogg Vorbis sound.
bool probeStream(const std::string& url, std::string& codec, int& bitrate, std::string& err,
                 const std::atomic<bool>* cancel);

}  // namespace wd
