// A radio station as listed by the Radio Browser directory (radio-browser.info), or a stream address.
#pragma once
#include <string>
#include "json.h"

namespace wd {

struct Station {
  std::string uuid;         // Radio Browser stationuuid; empty for a stream address the user typed
  std::string changeUuid;   // changes whenever the directory entry is edited
  std::string name;         // cleaned for display
  std::string url;          // address as listed (may be a playlist: .pls/.m3u/.m3u8)
  std::string urlResolved;  // direct stream address (directory's url_resolved, or last address that worked)
  std::string homepage, favicon, tags, country, countryCode, state, language, codec;
  int bitrate = 0;          // kbps, 0 unknown
  bool hls = false;
  bool lastCheckOk = true;
  int votes = 0, clickCount = 0, clickTrend = 0;
  std::string lastChange;   // directory lastchangetime (ISO 8601)
  double lat = 0, lon = 0;
  bool hasGeo = false;

  bool empty() const { return uuid.empty() && url.empty() && urlResolved.empty(); }
  std::string key() const;       // identity for favorites/recents: uuid, else url
  std::string playUrl() const;   // urlResolved if set, else url
  std::string location() const;  // "Pennsylvania, United States"
  std::string quality() const;   // "MP3 128 kbps", "AAC+ 64 kbps, HLS"
  std::string genre(int maxTags = 3) const;  // "Jazz, Bebop" (title-cased, deduplicated)
  std::string hdChannel() const; // "HD2" if the name or tags show an HD Radio channel, else ""
  bool isHdRadio() const { return !hdChannel().empty(); }
  bool playable() const;         // codec Berry Burst Radio can decode (MP3, AAC, AAC+, Ogg Vorbis, or unknown)

  Json toJson() const;                          // Berry Burst Radio's own storage format
  static Station fromJson(const Json& j);
  static Station fromDirectoryJson(const Json& j);  // a Radio Browser station record
};

// "The United States Of America" -> "United States", "The United Kingdom Of Great Britain..." -> "United Kingdom"
std::string shortCountryName(const std::string& directoryName, const std::string& code);

}  // namespace wd
