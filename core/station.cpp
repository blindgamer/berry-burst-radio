// Station record helpers.
#include "station.h"

#include <cstring>

#include "common.h"

namespace wd {

namespace {
struct NameMap {
  const char* code;
  const char* name;
};
const NameMap kCountryNames[] = {
    {"US", "United States"}, {"GB", "United Kingdom"}, {"RU", "Russia"}, {"KR", "South Korea"},
    {"KP", "North Korea"}, {"IR", "Iran"}, {"MK", "North Macedonia"}, {"MD", "Moldova"},
    {"LA", "Laos"}, {"TW", "Taiwan"}, {"TZ", "Tanzania"}, {"VE", "Venezuela"},
    {"CD", "DR Congo"}, {"CG", "Congo"}, {"AE", "United Arab Emirates"}, {"BS", "Bahamas"},
    {"CC", "Cocos Islands"}, {"CF", "Central African Republic"}, {"CK", "Cook Islands"},
    {"DO", "Dominican Republic"}, {"FK", "Falkland Islands"}, {"FO", "Faroe Islands"},
    {"GM", "Gambia"}, {"KM", "Comoros"}, {"KY", "Cayman Islands"}, {"MH", "Marshall Islands"},
    {"NE", "Niger"}, {"NL", "Netherlands"}, {"PH", "Philippines"}, {"SD", "Sudan"},
    {"SH", "Saint Helena"}, {"SX", "Sint Maarten"}, {"TC", "Turks and Caicos Islands"},
    {"TF", "French Southern Territories"}, {"UM", "US Minor Outlying Islands"}, {"VA", "Vatican City"},
    {"VC", "Saint Vincent and the Grenadines"}, {"BO", "Bolivia"}, {"SY", "Syria"}, {"VN", "Vietnam"},
    {"CZ", "Czechia"}, {"PM", "Saint Pierre and Miquelon"}, {"IO", "British Indian Ocean Territory"},
};

const NameMap kUsStates[] = {
    {"AL", "Alabama"}, {"AK", "Alaska"}, {"AZ", "Arizona"}, {"AR", "Arkansas"}, {"CA", "California"},
    {"CO", "Colorado"}, {"CT", "Connecticut"}, {"DE", "Delaware"}, {"FL", "Florida"}, {"GA", "Georgia"},
    {"HI", "Hawaii"}, {"ID", "Idaho"}, {"IL", "Illinois"}, {"IN", "Indiana"}, {"IA", "Iowa"},
    {"KS", "Kansas"}, {"KY", "Kentucky"}, {"LA", "Louisiana"}, {"ME", "Maine"}, {"MD", "Maryland"},
    {"MA", "Massachusetts"}, {"MI", "Michigan"}, {"MN", "Minnesota"}, {"MS", "Mississippi"},
    {"MO", "Missouri"}, {"MT", "Montana"}, {"NE", "Nebraska"}, {"NV", "Nevada"}, {"NH", "New Hampshire"},
    {"NJ", "New Jersey"}, {"NM", "New Mexico"}, {"NY", "New York"}, {"NC", "North Carolina"},
    {"ND", "North Dakota"}, {"OH", "Ohio"}, {"OK", "Oklahoma"}, {"OR", "Oregon"}, {"PA", "Pennsylvania"},
    {"RI", "Rhode Island"}, {"SC", "South Carolina"}, {"SD", "South Dakota"}, {"TN", "Tennessee"},
    {"TX", "Texas"}, {"UT", "Utah"}, {"VT", "Vermont"}, {"VA", "Virginia"}, {"WA", "Washington"},
    {"WV", "West Virginia"}, {"WI", "Wisconsin"}, {"WY", "Wyoming"}, {"DC", "District of Columbia"},
    {"PR", "Puerto Rico"},
};

std::string upper(std::string s) {
  for (auto& c : s)
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
  return s;
}

std::string expandUsState(const std::string& state) {
  std::string t = trim(state);
  if (t.size() == 2) {
    std::string u = upper(t);
    for (auto& s : kUsStates)
      if (u == s.code) return s.name;
  }
  return t;
}

// "Islamic Republic Of Iran" style names: drop a leading "The", lower-case small words.
std::string tidyCountry(const std::string& name) {
  std::string n = trim(name);
  if (startsWith(n, "The ")) n = n.substr(4);
  static const char* small[] = {" Of ", " And ", " The ", " Da "};
  for (const char* w : small) {
    std::string lw = toLower(w);
    size_t p;
    while ((p = n.find(w)) != std::string::npos) n.replace(p, strlen(w), lw);
  }
  return n;
}
}  // namespace

std::string shortCountryName(const std::string& directoryName, const std::string& code) {
  std::string c = upper(trim(code));
  for (auto& m : kCountryNames)
    if (c == m.code) return m.name;
  if (directoryName.empty()) return c;
  return tidyCountry(directoryName);
}

std::string Station::key() const { return !uuid.empty() ? uuid : (!url.empty() ? url : urlResolved); }
std::string Station::playUrl() const { return !urlResolved.empty() ? urlResolved : url; }

std::string Station::location() const {
  std::string c = shortCountryName(country, countryCode);
  std::string s = cleanText(state);
  if (upper(countryCode) == "US") s = expandUsState(s);
  if (!s.empty() && !iequals(s, c) && s.find("http") == std::string::npos) return c.empty() ? s : s + ", " + c;
  return c;
}

std::string Station::quality() const {
  std::string q = codec.empty() || iequals(codec, "UNKNOWN") ? std::string() : codec;
  size_t comma = q.find(',');  // "AAC,H.264"
  if (comma != std::string::npos) q.resize(comma);
  if (bitrate > 0) q += (q.empty() ? "" : " ") + std::to_string(bitrate) + " kbps";
  if (hls) q += q.empty() ? "HLS" : ", HLS";
  return q;
}

std::string Station::genre(int maxTags) const {
  std::vector<std::string> out;
  for (auto& raw : split(tags, ',')) {
    std::string t = cleanText(raw);
    if (t.empty() || t.size() > 28 || icontains(t, "http") || icontains(t, "www.")) continue;
    bool dup = false;
    for (auto& o : out)
      if (iequals(o, t)) dup = true;
    if (dup) continue;
    out.push_back(titleCase(t));
    if ((int)out.size() >= maxTags) break;
  }
  return join(out, ", ");
}

std::string Station::hdChannel() const {
  std::string s = toLower(name + " , " + tags);
  for (size_t i = 0; i + 2 < s.size(); ++i) {
    if (s[i] != 'h' || s[i + 1] != 'd') continue;
    if (i > 0 && ((s[i - 1] >= 'a' && s[i - 1] <= 'z') || (s[i - 1] >= '0' && s[i - 1] <= '9'))) continue;
    size_t j = i + 2;
    if (j < s.size() && (s[j] == '-' || s[j] == ' ')) ++j;
    if (j < s.size() && s[j] >= '1' && s[j] <= '9') {
      size_t k = j + 1;
      if (k < s.size() && s[k] >= '0' && s[k] <= '9') continue;  // "hd 100.3" is not a channel
      return std::string("HD") + s[j];
    }
    if (s.compare(i, 8, "hd radio") == 0) return "HD Radio";
  }
  return std::string();
}

bool Station::playable() const {
  std::string c = upper(trim(codec));
  if (c.empty() || c == "UNKNOWN" || c == "MP3" || c == "AAC" || c == "AAC+" || c == "VORBIS") return true;
  // Ogg: Vorbis plays. The directory calls Opus in Ogg "OGG" too; such a station says Opus in its name or address.
  if (c == "OGG") return !icontains(name, "opus") && !icontains(url, "opus") && !icontains(urlResolved, "opus");
  return false;
}

Json Station::toJson() const {
  Json j = Json::object();
  j.set("uuid", uuid);
  j.set("changeuuid", changeUuid);
  j.set("name", name);
  j.set("url", url);
  j.set("url_resolved", urlResolved);
  j.set("homepage", homepage);
  j.set("favicon", favicon);
  j.set("tags", tags);
  j.set("country", country);
  j.set("countrycode", countryCode);
  j.set("state", state);
  j.set("language", language);
  j.set("codec", codec);
  j.set("bitrate", bitrate);
  j.set("hls", hls);
  j.set("lastcheckok", lastCheckOk);
  j.set("votes", votes);
  j.set("clickcount", clickCount);
  j.set("clicktrend", clickTrend);
  j.set("lastchange", lastChange);
  if (hasGeo) {
    j.set("lat", lat);
    j.set("lon", lon);
  }
  return j;
}

Station Station::fromJson(const Json& j) {
  Station s;
  s.uuid = j["uuid"].str(j["stationuuid"].str());
  s.changeUuid = j["changeuuid"].str();
  s.name = cleanText(j["name"].str());
  s.url = trim(j["url"].str());
  s.urlResolved = trim(j["url_resolved"].str());
  s.homepage = trim(j["homepage"].str());
  s.favicon = trim(j["favicon"].str());
  s.tags = j["tags"].str();
  s.country = cleanText(j["country"].str());
  s.countryCode = upper(trim(j["countrycode"].str()));
  s.state = cleanText(j["state"].str());
  s.language = cleanText(j["language"].str());
  s.codec = trim(j["codec"].str());
  s.bitrate = j["bitrate"].integer();
  s.hls = j["hls"].boolean();
  s.lastCheckOk = j.has("lastcheckok") ? j["lastcheckok"].boolean(true) : true;
  s.votes = j["votes"].integer();
  s.clickCount = j["clickcount"].integer();
  s.clickTrend = j["clicktrend"].integer();
  s.lastChange = j["lastchange"].str(j["lastchangetime_iso8601"].str());
  if (j.has("lat") || j.has("geo_lat")) {
    const Json& la = j.has("lat") ? j["lat"] : j["geo_lat"];
    const Json& lo = j.has("lon") ? j["lon"] : j["geo_long"];
    if (!la.isNull() && !lo.isNull()) {
      s.lat = la.num();
      s.lon = lo.num();
      s.hasGeo = true;
    }
  }
  if (s.name.empty()) s.name = s.urlResolved.empty() ? s.url : s.urlResolved;
  return s;
}

Station Station::fromDirectoryJson(const Json& j) { return fromJson(j); }

}  // namespace wd
