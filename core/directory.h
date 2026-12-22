// Radio Browser (radio-browser.info) client: free, open directory of ~68,000 stations in 234 countries,
// searched together with the app's own list of stations Radio Browser lacks (catalog.h: iHeartRadio stations,
// NOAA Weather Radio). All calls block — run them through AppCore::runAsync. Thread-safe.
#pragma once
#include <mutex>
#include <string>
#include <vector>
#include "station.h"

namespace wd {

struct Facet {
  std::string name;      // country / state / language / genre tag as the directory spells it
  std::string code;      // country code ("US") for countries, else ""
  std::string display;   // tidied name for the screen ("United States", "Classic Rock")
  int stationCount = 0;
};

struct SearchQuery {
  std::string name;          // words in the station name
  std::string countryCode;   // "US"
  std::string state;         // state / region name as the directory spells it
  std::string language;      // directory language name ("english")
  std::string tag;           // directory genre tag ("jazz"), exact
  bool hdRadioOnly = false;  // only stations whose name/tags show an HD Radio channel (HD1, HD2, ...)
  bool internetOnly = false; // only internet-only stations (the Internet Radio page; the app's own list only)
  bool playableOnly = true;  // drop codecs Berry Burst Radio cannot play (Ogg, FLAC, video)
  bool hideBroken = true;    // drop stations failing the directory's checks
  enum class Order { Popular, Trending, Votes, Name, RecentlyChanged, Bitrate };
  Order order = Order::Popular;
  int limit = 200;
  int offset = 0;
};

class Directory {
 public:
  Directory();
  // Radio Browser's page of q.limit stations from q.offset, with the app's own list's stations for the same
  // query mixed in (a page of them too; none for Popular or Trending with no other choice made). *more says
  // whether another page likely exists (hdRadioOnly lists come in one page). When Radio Browser doesn't
  // answer, the app's own stations still come back, if there are any.
  bool search(const SearchQuery& q, std::vector<Station>& out, std::string& err, bool* more = nullptr);
  bool byUuids(const std::vector<std::string>& uuids, std::vector<Station>& out, std::string& err);
  bool countries(std::vector<Facet>& out, std::string& err);  // sorted by display name
  bool states(const std::string& countryCode, std::vector<Facet>& out, std::string& err);  // most stations first
  bool languages(std::vector<Facet>& out, std::string& err);  // most stations first
  bool tags(std::vector<Facet>& out, std::string& err, int limit = 400);  // most stations first
  void countClick(const std::string& uuid);  // tells the directory a station was played (best effort)
  // When a station's directory entry is gone: look for the station under the same name (and country).
  bool findReplacement(const Station& old, Station& out, std::string& err);
  std::string serverName() const;  // mirror in use, e.g. "de1.api.radio-browser.info"

 private:
  bool searchDirectory(const SearchQuery& q, std::vector<Station>& out, std::string& err, bool& more);
  bool getJson(const std::string& pathAndQuery, std::string& body, std::string& err,
               const std::string& postBody = std::string());
  mutable std::mutex m_;
  std::vector<std::string> servers_;
  size_t current_ = 0;
  std::vector<Facet> countriesCache_;  // for code -> directory country name
};

}  // namespace wd
