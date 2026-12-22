// Berry Burst Radio's own station list (see catalog.h). The data is one text block, a station per line and
// tab-separated fields, read once on first use. What the internet stream scanner changed since (stations it
// found or moved, and weather radio it kept off the list) is kept beside it, under a lock, and applied to every
// answer here.
#include "catalog.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "common.h"
#include "json.h"

namespace wd {
namespace {

// Keep in step with PREFIXES in tools/build_station_catalog.py: "~0".."~9", then "~A".."~Z", in an address
// stand for these.
const char* const kPrefixes[] = {
    "https://stream.revma.ihrhls.com/zc",
    "https://playerservices.streamtheworld.com/api/livestream-redirect/",
    "https://i.iheart.com/v3/re/assets/images/",
    "https://live.amperwave.net/direct/",
    "https://maestro.emfcdn.com/stream_for/",
    "https://playerservices.streamtheworld.com/pls/",
    ".securenetsystems.net/",
    "https://stingray.leanstream.co/",
    "https://wxradio.org/",
    "https://www.",
    "https://assets.laut.fm/",
    ".stream.laut.fm/",
    "https://laut.fm/",
    "https://api.somafm.com/",
    "https://somafm.com/",
};
constexpr size_t kPrefixCount = sizeof(kPrefixes) / sizeof(kPrefixes[0]);

struct Region {
  const char* code;
  const char* name;
};
const Region kUs[] = {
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
};
const Region kCa[] = {
    {"AB", "Alberta"}, {"BC", "British Columbia"}, {"MB", "Manitoba"}, {"NB", "New Brunswick"},
    {"NL", "Newfoundland and Labrador"}, {"NS", "Nova Scotia"}, {"NT", "Northwest Territories"},
    {"NU", "Nunavut"}, {"ON", "Ontario"}, {"PE", "Prince Edward Island"}, {"QC", "Quebec"},
    {"SK", "Saskatchewan"}, {"YT", "Yukon"},
};
const Region kAu[] = {
    {"NSW", "New South Wales"}, {"VIC", "Victoria"}, {"QLD", "Queensland"}, {"WA", "Western Australia"},
    {"SA", "South Australia"}, {"TAS", "Tasmania"}, {"ACT", "Australian Capital Territory"},
    {"NT", "Northern Territory"},
};

std::string countryName(const std::string& cc) {
  if (cc == "US") return "United States";
  if (cc == "CA") return "Canada";
  if (cc == "MX") return "Mexico";
  if (cc == "AU") return "Australia";
  if (cc == "NZ") return "New Zealand";
  if (cc == "PR") return "Puerto Rico";
  return cc;
}

struct Entry {
  std::string id, name, url, homepage, favicon, tags, cc, state, lang, codec;
  int bitrate = 0;
  int rank = 0;
  std::string haystack;  // lower-case name and search words
  std::vector<std::string> tagList;
  bool hd = false;
  bool internet = false;        // an internet-only station
  bool inRadioBrowser = false;  // Radio Browser lists it too: mixed lists show Radio Browser's entry
  std::string date;             // when the scanner found it ("" for the list as made)
};

std::string expand(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 40);
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '~' && i + 1 < s.size()) {
      char c = s[i + 1];
      if (c == '~') {
        out += '~';
        ++i;
        continue;
      }
      int idx = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'Z' ? 10 + (c - 'A') : -1;
      if (idx >= 0 && size_t(idx) < kPrefixCount) {
        out += kPrefixes[idx];
        ++i;
        continue;
      }
    }
    out += s[i];
  }
  return out;
}

std::vector<Entry> parse() {
  std::vector<Entry> v;
  v.reserve((size_t)std::max(0, kStationCatalogCount));
  const char* p = kStationCatalogText;
  while (*p) {
    const char* e = std::strchr(p, '\n');
    if (!e) e = p + std::strlen(p);
    std::string line(p, (size_t)(e - p));
    p = *e ? e + 1 : e;
    std::vector<std::string> f = split(line, '\t');
    if (f.size() < 13 || f[0].empty() || f[2].empty()) continue;
    Entry en;
    en.id = f[0];
    en.name = f[1];
    en.url = expand(f[2]);
    en.homepage = expand(f[3]);
    en.favicon = expand(f[4]);
    en.tags = f[5];
    en.cc = f[6];
    en.state = f[7];
    en.lang = f[8];
    en.codec = f[9];
    en.bitrate = std::atoi(f[10].c_str());
    en.rank = std::atoi(f[11].c_str());
    en.haystack = toLower(en.name) + " " + toLower(f[12]);
    for (auto& t : split(en.tags, ','))
      if (!trim(t).empty()) en.tagList.push_back(toLower(trim(t)));
    en.hd = std::find(en.tagList.begin(), en.tagList.end(), "hd radio") != en.tagList.end();
    en.internet = !internetSourceOf(en.id).empty();
    en.inRadioBrowser = f.size() > 13 && f[13].find('r') != std::string::npos;
    v.push_back(std::move(en));
  }
  return v;
}

const std::vector<Entry>& entries() {
  static const std::vector<Entry>& v = *new std::vector<Entry>(parse());  // thread-safe first use; never destroyed
  return v;
}

const std::unordered_map<std::string, size_t>& entryIndex() {
  static const std::unordered_map<std::string, size_t>& m = *[] {  // never destroyed, as entries()
    auto* px = new std::unordered_map<std::string, size_t>;
    auto& x = *px;
    const auto& v = entries();
    x.reserve(v.size() * 2);
    for (size_t i = 0; i < v.size(); ++i) x.emplace(v[i].id, i);
    return px;
  }();
  return m;
}

// What the scanner changed since the list was made. Every reader and writer holds m.
struct Overlay {
  std::mutex m;
  std::map<std::string, std::string> moved;    // id -> the stream's new address
  std::map<std::string, std::string> removed;  // id -> the day it was taken off the list
  std::vector<Entry> found;                    // stations the scanner added
  std::unordered_map<std::string, size_t> foundIndex;
  std::map<std::string, int> ranks;            // id -> listeners when last counted
  CatalogScanInfo info;
  bool dirty = false;
};
thread_local Overlay* tTestOverlay = nullptr;  // CatalogTestScope

Overlay& overlay() {
  if (tTestOverlay) return *tTestOverlay;
  static Overlay& o = *new Overlay;  // never destroyed: a scan finishing as the app quits may still use it
  return o;
}

// The entry with this id on the list or among those found (nullptr if neither); removed ones too.
const Entry* entryById(const Overlay& o, const std::string& id) {
  auto it = entryIndex().find(id);
  if (it != entryIndex().end()) return &entries()[it->second];
  auto f = o.foundIndex.find(id);
  return f != o.foundIndex.end() ? &o.found[f->second] : nullptr;
}

std::string urlOf(const Overlay& o, const Entry& e) {
  auto it = o.moved.find(e.id);
  return it != o.moved.end() ? it->second : e.url;
}

int rankOf(const Overlay& o, const Entry& e) {
  auto it = o.ranks.find(e.id);
  return it != o.ranks.end() ? it->second : e.rank;
}

// Every station on the list now (o.m held).
template <class F>
void forEachLive(const Overlay& o, F f) {
  for (const Entry& e : entries())
    if (!o.removed.count(e.id)) f(e);
  for (const Entry& e : o.found)
    if (!o.removed.count(e.id) && !entryIndex().count(e.id)) f(e);
}

Station toStation(const Overlay& o, const Entry& e) {
  Station s;
  s.uuid = std::string(kCatalogUuidPrefix) + e.id;
  s.name = e.name;
  s.url = urlOf(o, e);
  s.homepage = e.homepage;
  s.favicon = e.favicon;
  s.tags = e.tags;
  s.country = e.internet && e.cc.empty() ? std::string("Online only") : countryName(e.cc);
  s.countryCode = e.cc;
  s.state = e.state;
  s.language = e.lang;
  s.codec = e.codec;
  s.bitrate = e.bitrate;
  s.hls = icontains(s.url, ".m3u8");
  s.lastCheckOk = true;
  s.lastChange = e.date.empty() ? std::string(kStationCatalogDate) : e.date;
  return s;
}

Entry entryFrom(const CatalogAddition& a) {
  Entry e;
  e.id = a.id;
  e.name = cleanText(a.name);
  e.url = a.url;
  e.homepage = a.homepage;
  e.favicon = a.favicon;
  e.tags = a.tags;
  e.cc = a.cc;
  e.state = a.state;
  e.lang = a.lang;
  e.codec = a.codec;
  e.bitrate = a.bitrate;
  e.rank = a.rank;
  e.haystack = toLower(e.name) + " " + toLower(a.search);
  for (auto& t : split(e.tags, ','))
    if (!trim(t).empty()) e.tagList.push_back(toLower(trim(t)));
  e.hd = false;
  e.internet = !internetSourceOf(e.id).empty();
  e.date = isoDate(unixSeconds());
  return e;
}

const Region* regionTable(const std::string& cc, size_t& n) {
  if (cc == "US") {
    n = sizeof(kUs) / sizeof(kUs[0]);
    return kUs;
  }
  if (cc == "CA") {
    n = sizeof(kCa) / sizeof(kCa[0]);
    return kCa;
  }
  if (cc == "AU") {
    n = sizeof(kAu) / sizeof(kAu[0]);
    return kAu;
  }
  n = 0;
  return nullptr;
}

std::string upperAscii(std::string s) {
  for (auto& c : s)
    if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
  return s;
}

}  // namespace

CatalogTestScope::CatalogTestScope() : saved_(tTestOverlay) { tTestOverlay = new Overlay; }

CatalogTestScope::~CatalogTestScope() {
  delete tTestOverlay;
  tTestOverlay = static_cast<Overlay*>(saved_);
}

bool isCatalogUuid(const std::string& uuid) { return startsWith(uuid, kCatalogUuidPrefix); }

size_t catalogSize() {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  size_t n = 0;
  forEachLive(o, [&](const Entry&) { ++n; });
  return n;
}

std::string catalogSummary() {
  std::string n = std::to_string(catalogSize());
  for (int i = int(n.size()) - 3; i > 0; i -= 3) n.insert(size_t(i), ",");
  static const char* const kMonths[] = {"January", "February", "March",     "April",   "May",      "June",
                                        "July",    "August",   "September", "October", "November", "December"};
  int y = 0, m = 0, d = 0;
  std::string when;
  if (std::sscanf(kStationCatalogDate, "%d-%d-%d", &y, &m, &d) == 3 && m >= 1 && m <= 12)
    when = std::string(kMonths[m - 1]) + " " + std::to_string(d) + ", " + std::to_string(y);
  return n + " more stations in Berry Burst Radio's own list (iHeartRadio, NOAA Weather Radio, and internet-only "
             "stations from laut.fm, SomaFM and the Icecast directory" +
         (when.empty() ? std::string(")") : "; every stream checked " + when + ")");
}

std::string expandRegionName(const std::string& countryCode, const std::string& state) {
  std::string t = trim(state);
  size_t n = 0;
  const Region* r = regionTable(upperAscii(trim(countryCode)), n);
  if (r && t.size() >= 2 && t.size() <= 3) {
    std::string u = upperAscii(t);
    for (size_t i = 0; i < n; ++i)
      if (u == r[i].code) return r[i].name;
  }
  return t;
}

std::vector<Station> catalogSearch(const SearchQuery& q) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  std::vector<const Entry*> hits;
  std::vector<std::string> words;
  for (auto& w : split(toLower(trim(q.name)), ' '))
    if (!w.empty()) words.push_back(w);
  std::string cc = upperAscii(trim(q.countryCode));
  std::string state = toLower(expandRegionName(cc.empty() ? "US" : cc, q.state));
  std::string lang = toLower(trim(q.language));
  std::string tag = toLower(trim(q.tag));
  forEachLive(o, [&](const Entry& e) {
    // The Internet Radio page lists every internet-only station; other lists leave out those Radio Browser
    // has too (its entry shows there instead).
    if (q.internetOnly ? !e.internet : e.inRadioBrowser) return;
    if (!cc.empty() && e.cc != cc) return;
    if (!state.empty() && toLower(e.state) != state) return;
    if (!lang.empty() && toLower(e.lang) != lang) return;
    if (!tag.empty() && std::find(e.tagList.begin(), e.tagList.end(), tag) == e.tagList.end()) return;
    if (q.hdRadioOnly && !e.hd) return;
    for (auto& w : words)
      if (e.haystack.find(w) == std::string::npos) return;
    hits.push_back(&e);
  });
  switch (q.order) {
    case SearchQuery::Order::Name:
      std::stable_sort(hits.begin(), hits.end(),
                       [](const Entry* a, const Entry* b) { return toLower(a->name) < toLower(b->name); });
      break;
    case SearchQuery::Order::Bitrate:
      std::stable_sort(hits.begin(), hits.end(), [](const Entry* a, const Entry* b) { return a->bitrate > b->bitrate; });
      break;
    case SearchQuery::Order::RecentlyChanged:
      break;
    default:
      if (q.internetOnly) {  // most listeners first, then A to Z
        std::vector<std::pair<int, const Entry*>> r;
        r.reserve(hits.size());
        for (const Entry* e : hits) r.push_back({rankOf(o, *e), e});
        std::stable_sort(r.begin(), r.end(), [](const std::pair<int, const Entry*>& a, const std::pair<int, const Entry*>& b) {
          if (a.first != b.first) return a.first > b.first;
          return toLower(a.second->name) < toLower(b.second->name);
        });
        for (size_t i = 0; i < r.size(); ++i) hits[i] = r[i].second;
      } else {
        std::stable_sort(hits.begin(), hits.end(),
                         [&o](const Entry* a, const Entry* b) { return rankOf(o, *a) > rankOf(o, *b); });
      }
      break;
  }
  std::vector<Station> out;
  out.reserve(hits.size());
  for (const Entry* e : hits) {
    Station s = toStation(o, *e);
    if (q.playableOnly && !s.playable()) continue;
    out.push_back(std::move(s));
  }
  return out;
}

bool catalogStation(const std::string& uuid, Station& out) {
  if (!isCatalogUuid(uuid)) return false;
  std::string id = uuid.substr(std::strlen(kCatalogUuidPrefix));
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  if (o.removed.count(id)) return false;  // off the list: gone
  const Entry* e = entryById(o, id);
  if (!e) return false;
  out = toStation(o, *e);
  return true;
}

bool catalogFindByName(const std::string& name, const std::string& countryCode, Station& out) {
  auto simple = [](const std::string& s) {
    std::string o;
    for (char c : toLower(s))
      if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (unsigned char)c >= 0x80) o += c;
    return o;
  };
  std::string want = simple(name);
  if (want.empty()) return false;
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  bool got = false;
  forEachLive(o, [&](const Entry& e) {
    if (got || (!countryCode.empty() && !iequals(e.cc, countryCode))) return;
    if (simple(e.name) == want) {
      out = toStation(o, e);
      got = true;
    }
  });
  return got;
}

// ---- NOAA Weather Radio ----

bool isNwrCallSign(const std::string& word) {
  std::string w;
  for (char c : word) w += (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
  auto digits = [&](size_t from) {
    if (from >= w.size()) return false;
    for (size_t i = from; i < w.size(); ++i)
      if (w[i] < '0' || w[i] > '9') return false;
    return true;
  };
  if (w.size() == 5 && digits(3)) {
    static const char* const k2[] = {"KAD", "KAE", "KBA", "KDO", "KDX", "KEB", "KEC", "KGG", "KHA", "KHB", "KHC",
                                     "KID", "KIG", "KIH", "KJY", "KQC", "KSC", "KWL", "KWN", "KWO", "KXI", "KZZ",
                                     "WSM", "WWF", "WWG", "WWH", "WWQ", "WXJ", "WXK", "WXL", "WXM", "WXN"};
    for (const char* p : k2)
      if (w.compare(0, 3, p) == 0) return true;
  }
  if (w.size() == 6 && digits(3))
    for (const char* p : {"KBS", "KPS", "KUT", "WNG"})
      if (w.compare(0, 3, p) == 0) return true;
  return w.size() == 6 && w.compare(0, 2, "WZ") == 0 && digits(2);
}

namespace {

// The NOAA Weather Radio call sign a name gives, upper-case: "" if none, or if it gives two different ones.
std::string nwrCallIn(const std::string& name) {
  std::string call, w;
  bool two = false;
  auto take = [&] {
    if (!w.empty() && isNwrCallSign(w)) {
      std::string up;
      for (char c : w) up += (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
      if (!call.empty() && call != up) two = true;
      call = up;
    }
    w.clear();
  };
  for (char c : name) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) w += c;
    else take();
  }
  take();
  return two ? std::string() : call;
}

bool looksLikeWeatherRadio(const Station& s) {
  std::string n = toLower(s.name), t = toLower(s.tags);
  if (t.find("weather") != std::string::npos || n.find("weather") != std::string::npos ||
      n.find("noaa") != std::string::npos)
    return true;
  for (auto& w : split(n, ' '))
    if (w == "nws" || w == "nwr" || w == "wx") return true;
  return false;
}

}  // namespace

std::string weatherTransmitterOf(const Station& s) { return looksLikeWeatherRadio(s) ? nwrCallIn(s.name) : ""; }

std::vector<Station> catalogTransmitterStreams(const std::string& callSign) {
  std::vector<Station> out;
  std::string want = nwrCallIn(callSign);
  if (want.empty()) return out;
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  forEachLive(o, [&](const Entry& e) {
    if (e.internet || std::find(e.tagList.begin(), e.tagList.end(), "weather radio") == e.tagList.end()) return;
    if (nwrCallIn(e.name) == want) out.push_back(toStation(o, e));
  });
  return out;
}

// The facet counts count what the mixed lists show: not the internet-only stations Radio Browser has too.
std::map<std::string, int> catalogCountries() {
  std::map<std::string, int> m;
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  forEachLive(o, [&](const Entry& e) {
    if (!e.inRadioBrowser && !e.cc.empty()) ++m[e.cc];
  });
  return m;
}

std::map<std::string, int> catalogStates(const std::string& countryCode) {
  std::map<std::string, int> m;
  std::string cc = upperAscii(trim(countryCode));
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  forEachLive(o, [&](const Entry& e) {
    if (!e.inRadioBrowser && e.cc == cc && !e.state.empty()) ++m[e.state];
  });
  return m;
}

std::map<std::string, int> catalogTags() {
  std::map<std::string, int> m;
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  forEachLive(o, [&](const Entry& e) {
    if (!e.inRadioBrowser)
      for (auto& t : e.tagList) ++m[t];
  });
  return m;
}

std::map<std::string, int> catalogLanguages() {
  std::map<std::string, int> m;
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  forEachLive(o, [&](const Entry& e) {
    if (!e.inRadioBrowser && !e.lang.empty()) ++m[toLower(e.lang)];
  });
  return m;
}

// ---------------------------------------------------------------------------------------------
// internet-only stations

std::string internetSourceOf(const std::string& uuidOrId) {
  std::string id = isCatalogUuid(uuidOrId) ? uuidOrId.substr(std::strlen(kCatalogUuidPrefix)) : uuidOrId;
  for (const char* s : {"lautfm", "somafm", "icecast"})
    if (startsWith(id, std::string(s) + "-") && id.size() > std::strlen(s) + 1) return s;
  return "";
}

bool isInternetOnlyUuid(const std::string& uuid) { return isCatalogUuid(uuid) && !internetSourceOf(uuid).empty(); }

std::string internetSourceTitle(const std::string& source) {
  if (source == "lautfm") return "laut.fm";
  if (source == "somafm") return "SomaFM";
  if (source == "icecast") return "the Icecast directory";
  return source;
}

std::string icecastNameKey(const std::string& name) {
  uint64_t h = 0xcbf29ce484222325ULL;
  int n = 0;
  for (unsigned char b : name) {
    if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
    if ((b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || b >= 0x80) {
      h ^= b;
      h *= 0x100000001b3ULL;
      ++n;
    }
  }
  if (!n) return "";
  char buf[20];
  std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
  return std::string(buf, 12);
}

size_t catalogInternetCount() {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  size_t n = 0;
  forEachLive(o, [&](const Entry& e) {
    if (e.internet) ++n;
  });
  return n;
}

std::vector<Facet> catalogInternetGenres() {
  std::map<std::string, int> m;
  {
    Overlay& o = overlay();
    std::lock_guard<std::mutex> lk(o.m);
    forEachLive(o, [&](const Entry& e) {
      if (e.internet)
        for (auto& t : e.tagList) ++m[t];
    });
  }
  std::vector<Facet> out;
  for (auto& kv : m) {
    // Fewer than ten stations: mostly a station's own words (laut.fm's genres are free text), not a genre to
    // browse. About 230 genres are left.
    if (kv.second < 10) continue;
    Facet f;
    f.name = kv.first;
    f.display = titleCase(kv.first);
    f.stationCount = kv.second;
    out.push_back(f);
  }
  std::stable_sort(out.begin(), out.end(), [](const Facet& a, const Facet& b) { return a.stationCount > b.stationCount; });
  return out;
}

std::vector<InternetStream> catalogInternetStreams() {
  std::vector<InternetStream> out;
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  forEachLive(o, [&](const Entry& e) {
    if (!e.internet) return;
    InternetStream s;
    s.id = e.id;
    s.name = e.name;
    s.url = urlOf(o, e);
    s.rank = rankOf(o, e);
    s.found = !e.date.empty();
    out.push_back(std::move(s));
  });
  return out;
}

bool catalogKnowsId(const std::string& id) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  return entryById(o, id) != nullptr;
}

bool catalogIsRemoved(const std::string& id) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  return o.removed.count(id) > 0;
}

std::string catalogStreamUrl(const std::string& id) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  if (o.removed.count(id)) return "";
  const Entry* e = entryById(o, id);
  return e ? urlOf(o, *e) : "";
}

void catalogAdd(const CatalogAddition& a) {
  if (a.id.empty() || a.url.empty()) return;
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  o.removed.erase(a.id);
  auto it = entryIndex().find(a.id);
  if (it != entryIndex().end()) {  // on the list as made: listed again, perhaps at a new address
    if (entries()[it->second].url != a.url) o.moved[a.id] = a.url;
    else o.moved.erase(a.id);
  } else {
    Entry e = entryFrom(a);
    auto f = o.foundIndex.find(a.id);
    if (f != o.foundIndex.end()) {
      e.date = o.found[f->second].date;
      o.found[f->second] = std::move(e);
    } else {
      o.foundIndex[a.id] = o.found.size();
      o.found.push_back(std::move(e));
    }
    o.moved.erase(a.id);
  }
  o.dirty = true;
}

void catalogMove(const std::string& id, const std::string& url) {
  if (id.empty() || url.empty()) return;
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  auto it = entryIndex().find(id);
  if (it != entryIndex().end()) {
    if (entries()[it->second].url == url) o.moved.erase(id);
    else o.moved[id] = url;
  } else {
    auto f = o.foundIndex.find(id);
    if (f == o.foundIndex.end()) return;
    o.found[f->second].url = url;  // a station the scanner found: its own record changes
  }
  o.dirty = true;
}

void catalogRemove(const std::string& id) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  if (!entryById(o, id) || o.removed.count(id)) return;
  o.removed[id] = isoDate(unixSeconds());
  o.dirty = true;
}

void catalogRestore(const std::string& id) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  if (o.removed.erase(id)) o.dirty = true;
}

int catalogRestoreRemoved(const std::function<bool(const std::string& url)>& keepOff) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  int back = 0;
  for (auto it = o.removed.begin(); it != o.removed.end();) {
    const Entry* e = entryById(o, it->first);
    if (e && keepOff && keepOff(urlOf(o, *e))) {
      ++it;
      continue;
    }
    it = o.removed.erase(it);
    ++back;
  }
  if (back) o.dirty = true;
  return back;
}

void catalogSetRanks(const std::map<std::string, int>& listeners) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  for (auto& kv : listeners) {
    const Entry* e = entryById(o, kv.first);
    if (!e) continue;
    if (kv.second == e->rank) o.ranks.erase(kv.first);
    else o.ranks[kv.first] = kv.second;
  }
  o.dirty = true;
}

CatalogScanInfo catalogScanInfo() {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  return o.info;
}

void catalogSetScanInfo(const CatalogScanInfo& info) {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  o.info = info;
  o.dirty = true;
}

CatalogChangeCounts catalogChangeCounts() {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  CatalogChangeCounts c;
  for (auto& e : o.found)
    if (!o.removed.count(e.id)) ++c.found;
  for (auto& kv : o.moved)
    if (!o.removed.count(kv.first)) ++c.moved;
  c.removed = (int)o.removed.size();
  return c;
}

bool catalogChangesDirty() {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  return o.dirty;
}

void catalogForgetChanges() {
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  o.moved.clear();
  o.removed.clear();
  o.found.clear();
  o.foundIndex.clear();
  o.ranks.clear();
  o.info = CatalogScanInfo();
  o.dirty = false;
}

bool catalogSaveChanges(const std::string& path, std::string& err) {
  Json j = Json::object();
  {
    Overlay& o = overlay();
    std::lock_guard<std::mutex> lk(o.m);
    j.set("version", 1);
    j.set("listDate", kStationCatalogDate);
    j.set("lastScan", o.info.lastScan);
    j.set("lastIcecast", o.info.lastIcecast);
    j.set("lastReport", o.info.lastReport);
    Json moved = Json::object(), removed = Json::object(), ranks = Json::object(), found = Json::array();
    for (auto& kv : o.moved) moved.set(kv.first, kv.second);
    for (auto& kv : o.removed) removed.set(kv.first, kv.second);
    for (auto& kv : o.ranks) ranks.set(kv.first, kv.second);
    for (auto& e : o.found) {
      Json r = Json::object();
      r.set("id", e.id);
      r.set("name", e.name);
      r.set("url", e.url);
      r.set("homepage", e.homepage);
      r.set("favicon", e.favicon);
      r.set("tags", e.tags);
      r.set("cc", e.cc);
      r.set("state", e.state);
      r.set("lang", e.lang);
      r.set("codec", e.codec);
      r.set("bitrate", e.bitrate);
      r.set("rank", e.rank);
      std::string words = e.haystack.size() > toLower(e.name).size() ? e.haystack.substr(toLower(e.name).size() + 1) : "";
      r.set("search", words);
      r.set("date", e.date);
      found.push(r);
    }
    j.set("moved", moved);
    j.set("removed", removed);
    j.set("ranks", ranks);
    j.set("found", found);
    o.dirty = false;
  }
  if (!writeFileAtomic(path, j.dump())) {
    err = "couldn't write " + path;
    Overlay& o = overlay();
    std::lock_guard<std::mutex> lk(o.m);
    o.dirty = true;
    return false;
  }
  return true;
}

bool catalogLoadChanges(const std::string& path, std::string& err) {
  std::string text;
  catalogForgetChanges();
  if (!readFile(path, text)) return true;  // nothing changed yet
  std::string perr;
  Json j = Json::parse(text, &perr);
  if (!j.isObject()) {
    err = "the internet stream scanner's file couldn't be read" + (perr.empty() ? std::string() : ": " + perr);
    writeFileAtomic(path + ".damaged", text);
    return false;
  }
  Overlay& o = overlay();
  std::lock_guard<std::mutex> lk(o.m);
  o.info.lastScan = j["lastScan"].i64();
  o.info.lastIcecast = j["lastIcecast"].i64();
  o.info.lastReport = j["lastReport"].str();
  for (auto& r : j["found"].elements()) {
    CatalogAddition a;
    a.id = r["id"].str();
    a.name = r["name"].str();
    a.url = r["url"].str();
    if (a.id.empty() || a.url.empty() || entryIndex().count(a.id) || o.foundIndex.count(a.id)) continue;
    a.homepage = r["homepage"].str();
    a.favicon = r["favicon"].str();
    a.tags = r["tags"].str();
    a.cc = r["cc"].str();
    a.state = r["state"].str();
    a.lang = r["lang"].str();
    a.codec = r["codec"].str();
    a.bitrate = r["bitrate"].integer();
    a.rank = r["rank"].integer();
    a.search = r["search"].str();
    Entry e = entryFrom(a);
    e.date = r["date"].str(isoDate(unixSeconds()));
    o.foundIndex[e.id] = o.found.size();
    o.found.push_back(std::move(e));
  }
  for (auto& kv : j["moved"].items())
    if (entryById(o, kv.first) && !kv.second.str().empty()) o.moved[kv.first] = kv.second.str();
  for (auto& kv : j["removed"].items())
    if (entryById(o, kv.first)) o.removed[kv.first] = kv.second.str();
  for (auto& kv : j["ranks"].items())
    if (entryById(o, kv.first)) o.ranks[kv.first] = kv.second.integer();
  o.dirty = false;
  return true;
}

}  // namespace wd
