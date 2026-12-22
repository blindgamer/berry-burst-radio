// Radio Browser client (https://api.radio-browser.info). No key needed; asks for a descriptive
// User-Agent, which http adds (BerryBurstRadio/x.y.z).
#include "directory.h"

#include <algorithm>
#include <map>

#include "catalog.h"
#include "common.h"
#include "http.h"

namespace wd {

Directory::Directory() {
  servers_ = {"all.api.radio-browser.info", "de1.api.radio-browser.info", "de2.api.radio-browser.info",
              "fi1.api.radio-browser.info"};
}

std::string Directory::serverName() const {
  std::lock_guard<std::mutex> lk(m_);
  return servers_[current_];
}

bool Directory::getJson(const std::string& pathAndQuery, std::string& body, std::string& err,
                        const std::string& postBody) {
  size_t start;
  {
    std::lock_guard<std::mutex> lk(m_);
    start = current_;
  }
  std::string lastErr;
  for (size_t i = 0; i < servers_.size(); ++i) {
    size_t idx = (start + i) % servers_.size();
    HttpRequest req;
    req.url = "https://" + servers_[idx] + pathAndQuery;
    req.connectTimeoutMs = 8000;
    req.readTimeoutMs = 15000;
    if (!postBody.empty()) {
      req.method = "POST";
      req.body = postBody;
      req.headers.push_back({"Content-Type", "application/x-www-form-urlencoded"});
    }
    std::string e;
    if (httpFetch(req, body, e, 32u << 20)) {
      std::lock_guard<std::mutex> lk(m_);
      current_ = idx;
      return true;
    }
    logf("directory: %s failed: %s", req.url.c_str(), e.c_str());
    lastErr = e;
  }
  err = "The station directory isn't answering (" + lastErr + "). Check your internet connection and try again.";
  return false;
}

static bool parseStations(const std::string& body, std::vector<Station>& out, std::string& err) {
  std::string perr;
  Json j = Json::parse(body, &perr);
  if (!j.isArray()) {
    err = "The station directory sent something Berry Burst Radio didn't understand";
    return false;
  }
  out.reserve(out.size() + j.size());
  for (auto& e : j.elements()) {
    Station s = Station::fromDirectoryJson(e);
    if (s.playUrl().empty()) continue;
    out.push_back(std::move(s));
  }
  return true;
}

static const char* orderParam(SearchQuery::Order o, bool& reverse) {
  reverse = true;
  switch (o) {
    case SearchQuery::Order::Popular: return "clickcount";
    case SearchQuery::Order::Trending: return "clicktrend";
    case SearchQuery::Order::Votes: return "votes";
    case SearchQuery::Order::Name: reverse = false; return "name";
    case SearchQuery::Order::RecentlyChanged: return "lastchangetime";
    case SearchQuery::Order::Bitrate: return "bitrate";
  }
  return "clickcount";
}

static std::string searchPath(const SearchQuery& q, const std::string& nameOverride, int limit, int offset) {
  bool reverse = true;
  const char* order = orderParam(q.order, reverse);
  std::string p = "/json/stations/search?order=" + std::string(order) + "&reverse=" + (reverse ? "true" : "false");
  std::string name = nameOverride.empty() ? trim(q.name) : nameOverride;
  if (!name.empty()) p += "&name=" + urlEncode(name);
  if (!q.countryCode.empty()) p += "&countrycode=" + urlEncode(q.countryCode);
  if (!q.state.empty()) p += "&state=" + urlEncode(q.state);
  if (!q.language.empty()) p += "&language=" + urlEncode(q.language) + "&languageExact=true";
  if (!q.tag.empty()) p += "&tag=" + urlEncode(q.tag) + "&tagExact=true";
  if (q.hideBroken) p += "&hidebroken=true";
  p += "&limit=" + std::to_string(limit) + "&offset=" + std::to_string(offset);
  return p;
}

// The app's own stations for this query, a page of them at q.offset. None for the Popular and Trending lists
// with nothing else chosen: those rank Radio Browser's listeners' clicks, which the app's own list doesn't have.
static std::vector<Station> catalogPage(const SearchQuery& q, bool& more) {
  more = false;
  bool anyChoice = !trim(q.name).empty() || !q.countryCode.empty() || !q.state.empty() || !q.language.empty() ||
                   !q.tag.empty() || q.hdRadioOnly || q.internetOnly;
  if (!anyChoice) return {};
  std::vector<Station> all = catalogSearch(q);
  if (q.hdRadioOnly) return all;  // HD Radio lists come in one page
  size_t from = (size_t)std::max(0, q.offset), n = (size_t)std::max(1, q.limit);
  if (from >= all.size()) return {};
  more = all.size() > from + n;
  return std::vector<Station>(all.begin() + (long)from, all.begin() + (long)std::min(all.size(), from + n));
}

// One list from Radio Browser's page and the app's own: A to Z for Name, otherwise taking from each in turn
// (each is already best first). A station of the app's own list whose stream Radio Browser's page has is left
// out.
static void mergeLists(const SearchQuery& q, std::vector<Station>& rb, std::vector<Station>& own,
                       std::vector<Station>& out) {
  out.clear();
  out.reserve(rb.size() + own.size());
  std::vector<std::string> have;
  for (auto& s : rb) have.push_back(toLower(s.playUrl()));
  std::vector<Station> mine;
  for (auto& s : own)
    if (std::find(have.begin(), have.end(), toLower(s.playUrl())) == have.end()) mine.push_back(std::move(s));
  size_t i = 0, j = 0;
  if (q.order == SearchQuery::Order::Name) {
    while (i < rb.size() || j < mine.size()) {
      bool takeRb = j >= mine.size() || (i < rb.size() && toLower(rb[i].name) <= toLower(mine[j].name));
      out.push_back(std::move(takeRb ? rb[i++] : mine[j++]));
    }
    return;
  }
  while (i < rb.size() || j < mine.size()) {
    if (i < rb.size()) out.push_back(std::move(rb[i++]));
    if (j < mine.size()) out.push_back(std::move(mine[j++]));
  }
}

bool Directory::search(const SearchQuery& q, std::vector<Station>& out, std::string& err, bool* more) {
  out.clear();
  if (more) *more = false;
  bool ownMore = false;
  std::vector<Station> own = catalogPage(q, ownMore);
  if (q.internetOnly) {  // the Internet Radio page: the app's own list only, no network
    out = std::move(own);
    if (more) *more = ownMore;
    return true;
  }
  std::vector<Station> rb;
  bool rbMore = false;
  if (!searchDirectory(q, rb, err, rbMore)) {
    if (own.empty()) return false;
    logf("directory: Radio Browser didn't answer; showing %d stations from the app's own list", (int)own.size());
    err.clear();
    out = std::move(own);
    if (more) *more = ownMore;
    return true;
  }
  mergeLists(q, rb, own, out);
  if (more) *more = rbMore || ownMore;
  return true;
}

bool Directory::searchDirectory(const SearchQuery& q, std::vector<Station>& out, std::string& err, bool& more) {
  out.clear();
  more = false;
  std::string body;
  if (q.hdRadioOnly) {
    // One broad name search for "hd", then keep stations whose name/tags show an HD Radio channel.
    std::vector<Station> all;
    if (!getJson(searchPath(q, "hd", 1000, 0), body, err)) return false;
    if (!parseStations(body, all, err)) return false;
    if (trim(q.name).empty()) {
      // also stations tagged "hd radio"
      SearchQuery t = q;
      t.tag = "hd radio";
      std::string b2, e2;
      std::vector<Station> tagged;
      if (getJson(searchPath(t, "", 200, 0), b2, e2) && parseStations(b2, tagged, e2))
        all.insert(all.end(), tagged.begin(), tagged.end());
    }
    std::string nameFilter = trim(q.name);
    for (auto& s : all) {
      if (!s.isHdRadio()) continue;
      if (q.playableOnly && !s.playable()) continue;
      if (!nameFilter.empty() && !icontains(s.name, nameFilter)) continue;
      bool dup = false;
      for (auto& o : out)
        if (o.uuid == s.uuid) dup = true;
      if (!dup) out.push_back(s);
    }
    if ((int)out.size() > q.limit + q.offset) out.resize((size_t)(q.limit + q.offset));
    if (q.offset > 0) out.erase(out.begin(), out.begin() + std::min<size_t>(out.size(), (size_t)q.offset));
    return true;
  }
  if (!getJson(searchPath(q, "", q.limit, q.offset), body, err)) return false;
  std::vector<Station> all;
  if (!parseStations(body, all, err)) return false;
  more = (int)all.size() >= q.limit * 9 / 10;
  for (auto& s : all) {
    if (q.playableOnly && !s.playable()) continue;
    out.push_back(std::move(s));
  }
  return true;
}

bool Directory::byUuids(const std::vector<std::string>& ids, std::vector<Station>& out, std::string& err) {
  out.clear();
  std::vector<std::string> uuids;  // Radio Browser's; the app's own list answers for its stations
  for (auto& id : ids) {
    Station s;
    if (isCatalogUuid(id)) {
      if (catalogStation(id, s)) out.push_back(s);
    } else {
      uuids.push_back(id);
    }
  }
  if (uuids.empty()) return true;
  // The directory takes a comma-separated list; send in batches.
  for (size_t i = 0; i < uuids.size(); i += 100) {
    std::vector<std::string> part(uuids.begin() + (long)i, uuids.begin() + (long)std::min(uuids.size(), i + 100));
    std::string body;
    if (!getJson("/json/stations/byuuid", body, err, "uuids=" + urlEncode(join(part, ",")))) return false;
    if (!parseStations(body, out, err)) return false;
  }
  return true;
}

bool Directory::countries(std::vector<Facet>& out, std::string& err) {
  {
    std::lock_guard<std::mutex> lk(m_);
    if (!countriesCache_.empty()) {
      out = countriesCache_;
      return true;
    }
  }
  std::string body;
  if (!getJson("/json/countries?hidebroken=true", body, err)) return false;
  Json j = Json::parse(body);
  if (!j.isArray()) {
    err = "The station directory sent something Berry Burst Radio didn't understand";
    return false;
  }
  std::map<std::string, Facet> byCode;
  for (auto& e : j.elements()) {
    std::string code = e["iso_3166_1"].str();
    for (auto& c : code)
      if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    int n = e["stationcount"].integer();
    if (code.size() != 2 || n <= 0) continue;
    Facet& f = byCode[code];
    if (f.code.empty()) {
      f.code = code;
      f.name = trim(e["name"].str());
      f.display = shortCountryName(f.name, code);
    }
    f.stationCount += n;
  }
  for (auto& kv : catalogCountries()) {  // the app's own stations
    Facet& f = byCode[kv.first];
    if (f.code.empty()) {
      f.code = kv.first;
      f.name = kv.first == "US" ? "The United States Of America" : kv.first == "CA" ? "Canada"
               : kv.first == "MX" ? "Mexico" : kv.first == "AU" ? "Australia" : kv.first == "NZ" ? "New Zealand"
               : kv.first;
      f.display = shortCountryName(f.name, kv.first);
    }
    f.stationCount += kv.second;
  }
  out.clear();
  for (auto& kv : byCode) out.push_back(kv.second);
  std::sort(out.begin(), out.end(), [](const Facet& a, const Facet& b) { return toLower(a.display) < toLower(b.display); });
  std::lock_guard<std::mutex> lk(m_);
  countriesCache_ = out;
  return true;
}

bool Directory::states(const std::string& countryCode, std::vector<Facet>& out, std::string& err) {
  out.clear();
  std::vector<Facet> cs;
  if (!countries(cs, err)) return false;
  std::string countryName;
  for (auto& c : cs)
    if (iequals(c.code, countryCode)) countryName = c.name;
  if (countryName.empty()) return true;  // unknown country: no states
  std::string body;
  if (!getJson("/json/states/" + urlEncode(countryName) + "/?order=stationcount&reverse=true&hidebroken=true", body, err))
    return false;
  Json j = Json::parse(body);
  if (!j.isArray()) {
    err = "The station directory sent something Berry Burst Radio didn't understand";
    return false;
  }
  std::map<std::string, size_t> seen;
  bool us = iequals(countryCode, "US");
  for (auto& e : j.elements()) {
    std::string name = cleanText(e["name"].str());
    int n = e["stationcount"].integer();
    if (name.empty() || n <= 0 || icontains(name, "http") || name.size() > 60) continue;
    std::string k = toLower(name);
    auto it = seen.find(k);
    if (it != seen.end()) {
      out[it->second].stationCount += n;
      continue;
    }
    Facet f;
    f.name = name;
    f.display = name;
    if (us && name.size() == 2) {
      Station tmp;
      tmp.state = name;
      tmp.countryCode = "US";
      std::string loc = tmp.location();  // "New York, United States"
      size_t comma = loc.find(',');
      if (comma != std::string::npos) f.display = loc.substr(0, comma) + " (" + name + ")";
    }
    f.stationCount = n;
    seen[k] = out.size();
    out.push_back(f);
  }
  for (auto& kv : catalogStates(countryCode)) {  // the app's own stations, under the state's full name
    auto it = seen.find(toLower(kv.first));
    if (it != seen.end()) {
      out[it->second].stationCount += kv.second;
      continue;
    }
    Facet f;
    f.name = kv.first;
    f.display = kv.first;
    f.stationCount = kv.second;
    seen[toLower(kv.first)] = out.size();
    out.push_back(f);
  }
  std::stable_sort(out.begin(), out.end(), [](const Facet& a, const Facet& b) { return a.stationCount > b.stationCount; });
  return true;
}

static bool facetList(Directory* d, const std::string& body, std::vector<Facet>& out, std::string& err, bool title) {
  (void)d;
  Json j = Json::parse(body);
  if (!j.isArray()) {
    err = "The station directory sent something Berry Burst Radio didn't understand";
    return false;
  }
  out.clear();
  for (auto& e : j.elements()) {
    Facet f;
    f.name = trim(e["name"].str());
    f.stationCount = e["stationcount"].integer();
    if (f.name.empty() || f.stationCount <= 0 || f.name.size() > 40 || icontains(f.name, "http")) continue;
    f.display = title ? titleCase(cleanText(f.name)) : cleanText(f.name);
    out.push_back(f);
  }
  return true;
}

// Adds the app's own stations' counts to a facet list (same name, any case), then puts the list back in order,
// most stations first, keeping at most limit.
static void addCatalogCounts(std::vector<Facet>& out, const std::map<std::string, int>& counts, size_t limit) {
  for (auto& kv : counts) {
    bool found = false;
    for (auto& f : out)
      if (iequals(f.name, kv.first)) {
        f.stationCount += kv.second;
        found = true;
        break;
      }
    if (!found) {
      Facet f;
      f.name = kv.first;
      f.display = titleCase(kv.first);
      f.stationCount = kv.second;
      out.push_back(f);
    }
  }
  std::stable_sort(out.begin(), out.end(), [](const Facet& a, const Facet& b) { return a.stationCount > b.stationCount; });
  if (out.size() > limit) out.resize(limit);
}

bool Directory::languages(std::vector<Facet>& out, std::string& err) {
  std::string body;
  if (!getJson("/json/languages?order=stationcount&reverse=true&hidebroken=true&limit=300", body, err)) return false;
  if (!facetList(this, body, out, err, true)) return false;
  addCatalogCounts(out, catalogLanguages(), 300);
  return true;
}

bool Directory::tags(std::vector<Facet>& out, std::string& err, int limit) {
  std::string body;
  if (!getJson("/json/tags?order=stationcount&reverse=true&hidebroken=true&limit=" + std::to_string(limit), body, err))
    return false;
  if (!facetList(this, body, out, err, true)) return false;
  addCatalogCounts(out, catalogTags(), (size_t)std::max(1, limit));
  return true;
}

void Directory::countClick(const std::string& uuid) {
  if (uuid.empty() || isCatalogUuid(uuid)) return;  // only Radio Browser's own stations are counted there
  std::string body, err;
  getJson("/json/url/" + urlEncode(uuid), body, err);
}

static std::string simplify(const std::string& s) {
  std::string out;
  for (char c : toLower(s))
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (unsigned char)c >= 0x80) out += c;
  return out;
}

bool Directory::findReplacement(const Station& old, Station& out, std::string& err) {
  if (trim(old.name).empty()) return false;
  if (isCatalogUuid(old.uuid)) {  // from the app's own list: the same name there under a new entry
    Station s;
    if (catalogFindByName(old.name, old.countryCode, s) && s.uuid != old.uuid) {
      out = s;
      return true;
    }
  }
  std::string body;
  std::string p = "/json/stations/search?name=" + urlEncode(old.name) +
                  "&nameExact=true&hidebroken=true&order=clickcount&reverse=true&limit=20";
  if (!old.countryCode.empty()) p += "&countrycode=" + urlEncode(old.countryCode);
  std::vector<Station> found;
  if (!getJson(p, body, err) || !parseStations(body, found, err)) return false;
  if (found.empty()) {
    p = "/json/stations/search?name=" + urlEncode(old.name) + "&hidebroken=true&order=clickcount&reverse=true&limit=40";
    if (!old.countryCode.empty()) p += "&countrycode=" + urlEncode(old.countryCode);
    if (!getJson(p, body, err) || !parseStations(body, found, err)) return false;
  }
  std::string want = simplify(old.name);
  for (auto& s : found) {
    if (s.uuid == old.uuid) continue;
    if (!s.playable()) continue;
    if (simplify(s.name) == want) {
      out = s;
      return true;
    }
  }
  return false;
}

}  // namespace wd
