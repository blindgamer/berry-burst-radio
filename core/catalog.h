// Berry Burst Radio's own station list: stations the Radio Browser directory doesn't have, such as many US
// stations on iHeartRadio (Tampa's WiLD 94.1 among them), stations in Canada, Mexico, Australia and New Zealand,
// and NOAA Weather Radio streams; and internet-only stations (the Internet Radio page): laut.fm's stations,
// SomaFM's channels and streams from the Icecast directory, made for the internet and on no transmitter. The
// list is core/station_catalog_data.cpp, made by tools/build_station_catalog.py, which tests every stream before
// it goes in. Directory searches it together with Radio Browser, so these stations show up in Search, Near Me,
// HD Radio, Countries, Genres and Languages (an internet-only station Radio Browser has too shows there as
// Radio Browser's entry). While the app runs, the internet stream scanner (stream_scanner.h) adds stations its
// sources list and moves streams to their new addresses (nothing comes off the list for being down);
// those changes are kept in a file of their own (catalogLoadChanges) and apply to every answer here.
// No network; thread-safe.
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "directory.h"
#include "station.h"

namespace wd {

extern const int kStationCatalogCount;
extern const char kStationCatalogDate[];
extern const char kStationCatalogText[];

// Stations from the app's own list have a uuid starting with this; Radio Browser never sees them.
constexpr const char* kCatalogUuidPrefix = "bbr-";
bool isCatalogUuid(const std::string& uuid);

size_t catalogSize();  // stations on the list now
// For the help, About and Settings: "5,381 more stations in Berry Burst Radio's own list (iHeartRadio, NOAA
// Weather Radio and more; every stream checked December 11, 2026)".
std::string catalogSummary();
// Stations matching the query's name words (name, call letters, frequency, city), country, state (name or
// abbreviation), language, genre tag, HD Radio and playable filters, best first for the query's order:
// largest audience for Popular, Trending and Votes, A to Z for Name, highest bitrate for Bitrate.
std::vector<Station> catalogSearch(const SearchQuery& q);
bool catalogStation(const std::string& uuid, Station& out);
// A station of the list with the same name in the same country (for a station whose entry is gone).
bool catalogFindByName(const std::string& name, const std::string& countryCode, Station& out);
// How many stations the list adds to each facet the pages show.
std::map<std::string, int> catalogCountries();                             // country code -> stations
std::map<std::string, int> catalogStates(const std::string& countryCode);  // state name -> stations
std::map<std::string, int> catalogTags();                                  // genre tag -> stations
std::map<std::string, int> catalogLanguages();                             // language -> stations
// "Florida" for "FL" (US, Canada, Australia); other names unchanged.
std::string expandRegionName(const std::string& countryCode, const std::string& state);

// ---- NOAA Weather Radio ----
// A NOAA Weather Radio call sign, any case: these prefixes and two digits (KEC61, WXK58), KBS, KPS, KUT or WNG and
// three digits (WNG634), or WZ and four digits (WZ2531). Only these prefixes, so a station's "wow64" stream doesn't
// count. Keep in step with NWR_CALL_RE in tools/build_station_catalog.py.
bool isNwrCallSign(const std::string& word);
// The NOAA Weather Radio transmitter a station is a stream of: the call sign its name gives ("KIH35"), when it's
// weather radio by its tags or name. "" for any other station, or for a name giving two different call signs.
std::string weatherTransmitterOf(const Station& s);
// That transmitter's streams on the list, in the list's order: the same broadcast, for the same area. A weather
// stream's backup streams are the others.
std::vector<Station> catalogTransmitterStreams(const std::string& callSign);

// ---- internet-only stations ----
// Their ids start with the source: "lautfm-<laut.fm name>", "somafm-<channel>", "icecast-<name key>".
bool isInternetOnlyUuid(const std::string& uuid);
std::string internetSourceOf(const std::string& uuidOrId);   // "lautfm", "somafm", "icecast", else ""
std::string internetSourceTitle(const std::string& source);  // "laut.fm", "SomaFM", "the Icecast directory"
// The key an Icecast directory stream is found by: FNV-1a (64-bit, first 12 hex digits) over its name's letters
// and digits, ASCII letters lower-cased, other UTF-8 bytes kept. tools/build_station_catalog.py makes the same.
std::string icecastNameKey(const std::string& name);
size_t catalogInternetCount();               // internet-only stations on the list now
std::vector<Facet> catalogInternetGenres();  // their genres, most stations first

struct InternetStream {
  std::string id;      // without the uuid's "bbr-": "lautfm-80s"
  std::string name, url;
  int rank = 0;        // listeners when last counted
  bool found = false;  // added by the scanner since the list was made
};
std::vector<InternetStream> catalogInternetStreams();  // those on the list now
bool catalogKnowsId(const std::string& id);             // on the list, or taken off it
bool catalogIsRemoved(const std::string& id);
struct CatalogAddition {
  std::string id, name, url, homepage, favicon, tags, cc, state, lang, codec, search;
  int bitrate = 0, rank = 0;
};
void catalogAdd(const CatalogAddition& a);  // a station the scanner found (one already listed is updated)
void catalogMove(const std::string& id, const std::string& url);  // its stream's new address
void catalogRemove(const std::string& id);   // off the list: only weather radio found among the internet streams
void catalogRestore(const std::string& id);  // its source lists it again, or it plays again
// Nothing comes off the list for being down, however long: stations an earlier version took off go back on it,
// except those keepOff says stay off (weather radio found among the internet streams). How many came back.
int catalogRestoreRemoved(const std::function<bool(const std::string& url)>& keepOff);
void catalogSetRanks(const std::map<std::string, int>& listeners);  // id -> listeners now
std::string catalogStreamUrl(const std::string& id);  // the address on the list now, "" if none

struct CatalogScanInfo {
  int64_t lastScan = 0;      // unix seconds of the last full scan
  int64_t lastIcecast = 0;   // of the last Icecast directory download (it's large: weekly)
  std::string lastReport;    // "Added 12 new stations, ..." for Settings
};
CatalogScanInfo catalogScanInfo();
void catalogSetScanInfo(const CatalogScanInfo& info);
struct CatalogChangeCounts {
  int found = 0, moved = 0, removed = 0;  // since the list was made
};
CatalogChangeCounts catalogChangeCounts();
// The scanner's changes, kept in their own file. Loading replaces what is in memory.
bool catalogLoadChanges(const std::string& path, std::string& err);
bool catalogSaveChanges(const std::string& path, std::string& err);
// For the self-test: while one lives, the calling thread sees an empty list of changes of its own; the app's
// real one (and every other thread's view) is left as it was.
class CatalogTestScope {
 public:
  CatalogTestScope();
  ~CatalogTestScope();
  CatalogTestScope(const CatalogTestScope&) = delete;
  CatalogTestScope& operator=(const CatalogTestScope&) = delete;

 private:
  void* saved_;
};

bool catalogChangesDirty();
void catalogForgetChanges();  // back to the list as made (the self-test)

}  // namespace wd
