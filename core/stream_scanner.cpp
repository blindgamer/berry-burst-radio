// The internet stream scanner (see stream_scanner.h).
#include "stream_scanner.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>

#include "catalog.h"
#include "common.h"
#include "http.h"
#include "json.h"
#include "platform.h"
#include "stream.h"

namespace wd {
namespace {

// Never destroyed: a scan still finishing a request when the app quits must not find them gone.
std::mutex& folderMutex() {
  static std::mutex& m = *new std::mutex;
  return m;
}
std::string& folderPath() {
  static std::string& f = *new std::string;
  return f;
}

const char* const kLautfmApi = "https://api.laut.fm";
const char* const kSomaChannels = "https://api.somafm.com/channels.json";
const char* const kIcecastList = "https://dir.xiph.org/yp.xml";
const char* const kIcecastHome = "https://dir.xiph.org/";

// Waits ms, false when cancelled meanwhile.
bool pauseFor(int ms, const std::atomic<bool>& cancel) {
  int64_t until = monoMs() + ms;
  while (monoMs() < until) {
    if (cancel.load()) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  return !cancel.load();
}

bool fetch(const std::string& url, std::string& body, std::string& err, int& status, size_t maxBytes,
           const std::atomic<bool>* cancel) {
  HttpRequest req;
  req.url = url;
  req.headers.push_back({"Accept", "application/json, application/xml, text/xml, */*"});
  req.connectTimeoutMs = 10000;
  req.readTimeoutMs = 30000;
  status = 0;
  return httpFetch(req, body, err, maxBytes, &status, nullptr, cancel);
}

bool validLautfmName(const std::string& n) {
  if (n.empty() || n.size() > 80) return false;
  for (char c : n)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  return true;
}

std::string lowerAscii(std::string s) {
  for (auto& c : s)
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  return s;
}

std::string collapseSpaces(const std::string& s) {
  std::string out;
  bool space = false;
  for (char c : s) {
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      space = !out.empty();
      continue;
    }
    if (space) out += ' ';
    space = false;
    out += c;
  }
  return out;
}

// Genre words as laut.fm's users and Icecast servers write them -> the app's genre tags ("" leaves one out).
// Keep in step with TAG_FIX in tools/build_station_catalog.py.
const std::map<std::string, std::string>& tagFixes() {
  static const std::map<std::string, std::string>& m = *new std::map<std::string, std::string>{
      {"80er", "80s"}, {"90er", "90s"}, {"70er", "70s"}, {"60er", "60s"}, {"50er", "50s"}, {"00er", "2000s"},
      {"10er", "2010s"}, {"20er", "2020s"}, {"00s", "2000s"}, {"10s", "2010s"}, {"20s", "2020s"},
      {"dance & electronic", "dance,electronic"}, {"hip-hop", "hip hop"}, {"hiphop", "hip hop"},
      {"deutsch", "german"}, {"deutsch-rap", "german rap"}, {"deutschrap", "german rap"},
      {"deutscher hip-hop", "german hip hop"}, {"deutsch-pop", "german pop"}, {"deutsch-rock", "german rock"},
      {"deutsche schlager", "schlager"}, {"pop-schlager", "schlager"}, {"schlager-oldies", "schlager,oldies"},
      {"klassik", "classical"}, {"classic", "classical"}, {"volksmusik", "folk"}, {"weihnachtslieder", "christmas"},
      {"weihnachten", "christmas"}, {"x-mas", "christmas"}, {"xmas", "christmas"}, {"kinderlieder", "kids"},
      {"kinder", "kids"}, {"mittelalter", "medieval"}, {"lovesongs", "love songs"}, {"pop-rock", "pop rock"},
      {"indie-rock", "indie rock"}, {"indie-pop", "indie pop"}, {"synth-pop", "synthpop"},
      {"rock'n'roll", "rock n roll"}, {"rock & roll", "rock n roll"}, {"lo-fi", "lofi"}, {"querbeet", "variety"},
      {"mix", "variety"}, {"mixed", "variety"}, {"varied", "variety"}, {"various", "variety"},
      {"top40", "top 40"}, {"chr", "top 40"}, {"ac", "adult contemporary"}, {"hot ac", "adult contemporary"},
      {"religous", "religious"}, {"otr", "old time radio"}, {"world", "world music"}, {"h\xC3\xB6rspiel", "audio drama"},
      {"radio drama", "audio drama"}, {"r'n'b", "r&b"}, {"rnb", "r&b"}, {"drum & bass", "drum and bass"},
      {"dnb", "drum and bass"}, {"italo-disco", "italo disco"}, {"dance-pop", "dance pop"},
      {"singer-songwriter", "singer songwriter"}, {"post-punk", "post punk"}, {"classicrock", "classic rock"},
      {"smoothjazz", "smooth jazz"}, {"party-hits", "party"}, {"ballermann", "party"}, {"mallorca", "party"},
      {"karneval", "carnival"}, {"x mas", "christmas"}, {"aktuell", ""}, {"radio", ""}, {"music", ""}, {"all", ""},
      {"neu", ""}, {"newcomer", ""}, {"best of", ""}, {"live", ""}, {"liveshows", ""}, {"dj", ""}, {"beat", ""},
      {"english", ""}, {"mainstream", ""}, {"other", ""}, {"assorted", ""}, {"null", ""}, {"unspecified", ""},
      {"misc", ""}, {"genre", ""}, {"n a", ""}, {"n/a", ""}, {"audio", ""}, {"local", ""}, {"stream", ""},
      {"webradio", ""}, {"internet radio", ""}, {"online radio", ""}, {"remix", ""}, {"mashup", ""},
  };
  return m;
}

// Genres taken from the Icecast directory's free text. Keep in step with ICECAST_TAGS in the tool.
const std::set<std::string>& freeTextTags() {
  static const std::set<std::string>& s = *new std::set<std::string>{
      "pop", "rock", "jazz", "classical", "country", "dance", "electronic", "house", "techno", "trance", "hip hop",
      "rap", "metal", "oldies", "80s", "90s", "70s", "60s", "50s", "2000s", "2010s", "blues", "soul", "funk",
      "reggae", "latin", "ambient", "chillout", "chill", "lounge", "news", "talk", "sports", "christian", "gospel",
      "folk", "alternative", "indie", "punk", "top 40", "hits", "schlager", "disco", "r&b", "world music", "kids",
      "comedy", "classic rock", "smooth jazz", "easy listening", "adult contemporary", "religious", "islamic",
      "greek", "instrumental", "soundtrack", "old time radio", "audio drama", "edm", "dubstep", "drum and bass",
      "hardstyle", "hardcore", "trap", "new wave", "gothic", "industrial", "christmas", "celtic", "bluegrass",
      "americana", "reggaeton", "salsa", "tropical", "cumbia", "bachata", "merengue", "k-pop", "j-pop", "anime",
      "lofi", "classic hits", "inspirational", "variety", "eclectic", "experimental", "progressive rock",
      "hard rock", "heavy metal", "psychedelic", "ska", "swing", "big band", "opera", "piano", "acoustic",
      "electronica", "synthpop", "eurodance", "italo disco", "downtempo", "trip hop", "breakbeat", "deep house",
      "tech house", "progressive house", "psytrance", "rockabilly", "rock n roll", "grunge", "emo", "post punk",
      "britpop", "love songs", "medieval", "gaming", "ost", "bollywood", "afrobeats", "afro", "zouk", "kompa", "soca",
      "dancehall", "polka", "chanson", "flamenco", "tango", "fado", "rebetiko", "laiko", "gurbani", "kirtan",
      "quran", "worship", "praise", "contemporary christian", "urban", "vaporwave", "synthwave", "chiptune",
  };
  return s;
}

std::string fixTag(const std::string& w) {
  auto it = tagFixes().find(w);
  return it != tagFixes().end() ? it->second : w;
}

bool isWordChar(unsigned char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// Words of s: runs of ASCII letters and digits (case kept).
std::vector<std::string> wordsOf(const std::string& s) {
  std::vector<std::string> out;
  std::string w;
  for (unsigned char c : s) {
    if (isWordChar(c)) {
      w += (char)c;
    } else if (!w.empty()) {
      out.push_back(w);
      w.clear();
    }
  }
  if (!w.empty()) out.push_back(w);
  return out;
}

bool allUpper(const std::string& w, size_t from = 0) {
  for (size_t i = from; i < w.size(); ++i)
    if (!(w[i] >= 'A' && w[i] <= 'Z')) return false;
  return true;
}

bool looksLikeCallLetters(const std::string& w) {
  if (!allUpper(w)) return false;
  if ((w[0] == 'K' || w[0] == 'W') && w.size() == 4) return true;
  if (w[0] == 'C' && w.size() == 4 && std::strchr("FHIJK", w[1])) return true;
  if (w[0] == 'X' && (w.size() == 4 || w.size() == 5) && (w[1] == 'E' || w[1] == 'H')) return true;
  return false;
}

// "101.5", "88,7": a frequency.
bool hasFrequency(const std::string& s) {
  for (size_t i = 0; i < s.size(); ++i) {
    if (i > 0 && isWordChar((unsigned char)s[i - 1])) continue;
    size_t j = i, d = 0;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j, ++d;
    if (d < 2 || d > 3 || j >= s.size() || (s[j] != '.' && s[j] != ',')) continue;
    size_t k = j + 1, f = 0;
    while (k < s.size() && s[k] >= '0' && s[k] <= '9') ++k, ++f;
    if (f >= 1 && f <= 2 && (k >= s.size() || !isWordChar((unsigned char)s[k]))) return true;
  }
  return false;
}

bool hasWord(const std::vector<std::string>& lowerWords, const char* w) {
  return std::find(lowerWords.begin(), lowerWords.end(), w) != lowerWords.end();
}

std::string decodeXml(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '&') {
      out += s[i];
      continue;
    }
    size_t semi = s.find(';', i);
    if (semi == std::string::npos || semi - i > 10) {
      out += s[i];
      continue;
    }
    std::string ent = s.substr(i + 1, semi - i - 1);
    if (ent == "amp") out += '&';
    else if (ent == "lt") out += '<';
    else if (ent == "gt") out += '>';
    else if (ent == "quot") out += '"';
    else if (ent == "apos") out += '\'';
    else if (!ent.empty() && ent[0] == '#') {
      long cp = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X') ? std::strtol(ent.c_str() + 2, nullptr, 16)
                                                                      : std::strtol(ent.c_str() + 1, nullptr, 10);
      if (cp <= 0 || cp > 0x10FFFF) continue;
      if (cp < 0x80) out += char(cp);
      else if (cp < 0x800) out += char(0xC0 | (cp >> 6)), out += char(0x80 | (cp & 0x3F));
      else if (cp < 0x10000) out += char(0xE0 | (cp >> 12)), out += char(0x80 | ((cp >> 6) & 0x3F)), out += char(0x80 | (cp & 0x3F));
      else out += char(0xF0 | (cp >> 18)), out += char(0x80 | ((cp >> 12) & 0x3F)), out += char(0x80 | ((cp >> 6) & 0x3F)), out += char(0x80 | (cp & 0x3F));
    } else {
      out += s.substr(i, semi - i + 1);
    }
    i = semi;
  }
  return out;
}

// Weather radio streams: never scanned or tried, and never on the Internet Radio list. Weather radio isn't
// internet-only, and its lists' terms ask for direct listening by end users only (WXRadio) or personal use that
// doesn't burden their servers (weatherUSA). Known by the server (WXRadio, GWES, weatherUSA), an /NWR/ folder or
// an NWR call sign as the stream's name ("HotwX" at http://radio.weatherusa.net/NWR/KXI87.mp3).
bool offLimits(const std::string& url) {
  std::string u = lowerAscii(url);
  size_t a = u.find("://");
  a = a == std::string::npos ? 0 : a + 3;
  size_t b = u.find_first_of("/?#", a);
  std::string host = u.substr(a, b == std::string::npos ? std::string::npos : b - a);
  for (const char* w : {"wxradio", "gwes-cdn", "weatherusa", "weatherradio"})
    if (host.find(w) != std::string::npos) return true;
  if (b == std::string::npos) return false;
  size_t e = u.find_first_of("?#", b);
  std::string path = url.substr(b, e == std::string::npos ? std::string::npos : e - b);
  if (lowerAscii(path).find("/nwr/") != std::string::npos) return true;
  for (auto& w : wordsOf(path))
    if (isNwrCallSign(w)) return true;
  return false;
}

std::string xmlField(const std::string& block, const char* tag) {
  std::string open = std::string("<") + tag + ">", close = std::string("</") + tag + ">";
  size_t a = block.find(open);
  if (a == std::string::npos) return "";
  a += open.size();
  size_t b = block.find(close, a);
  if (b == std::string::npos) return "";
  std::string v = block.substr(a, b - a);
  if (startsWith(v, "<![CDATA[") && v.size() >= 12 && v.compare(v.size() - 3, 3, "]]>") == 0)
    return v.substr(9, v.size() - 12);
  return decodeXml(v);
}

bool playableType(const std::string& type) {  // (an Ogg stream may hold Opus: trying it tells)
  std::string t = lowerAscii(type);
  return t.find("mpeg") != std::string::npos || t.find("mp3") != std::string::npos || t.find("aac") != std::string::npos ||
         t.find("ogg") != std::string::npos || t.find("vorbis") != std::string::npos;
}

// A copy of the Icecast directory's addresses: name key -> addresses, best first. Kept from the last download,
// for looking up one station whose stream stopped.
std::string icecastIndexPath() { return pathJoin(internetScanFolder(), "Icecast directory index.json"); }

std::map<std::string, std::vector<std::string>> icecastByKey(const std::vector<IcecastEntry>& all) {
  std::map<std::string, std::vector<const IcecastEntry*>> groups;
  for (auto& e : all)
    if (!e.url.empty() && playableType(e.type)) groups[icecastNameKey(e.name)].push_back(&e);
  std::map<std::string, std::vector<std::string>> out;
  for (auto& kv : groups) {
    if (kv.first.empty()) continue;
    auto v = kv.second;
    std::stable_sort(v.begin(), v.end(), [](const IcecastEntry* a, const IcecastEntry* b) {
      bool am = lowerAscii(a->type).find("mpeg") != std::string::npos, bm = lowerAscii(b->type).find("mpeg") != std::string::npos;
      if (am != bm) return am;
      return std::min(a->bitrate, 320) > std::min(b->bitrate, 320);
    });
    auto& urls = out[kv.first];
    for (auto* e : v)
      if (std::find(urls.begin(), urls.end(), e->url) == urls.end() && urls.size() < 4) urls.push_back(e->url);
  }
  return out;
}

void saveIcecastIndex(const std::map<std::string, std::vector<std::string>>& byKey) {
  Json j = Json::object();
  j.set("date", unixSeconds());
  Json streams = Json::object();
  for (auto& kv : byKey) {
    Json a = Json::array();
    for (auto& u : kv.second) a.push(u);
    streams.set(kv.first, a);
  }
  j.set("streams", streams);
  makeDirs(internetScanFolder());
  writeFileAtomic(icecastIndexPath(), j.dump());
}

std::vector<std::string> cachedIcecastUrls(const std::string& key) {
  std::string text;
  if (!readFile(icecastIndexPath(), text)) return {};
  Json j = Json::parse(text);
  std::vector<std::string> out;
  for (auto& u : j["streams"][key].elements())
    if (!u.str().empty()) out.push_back(u.str());
  return out;
}

int idSuffixStart(const std::string& source) { return (int)source.size() + 1; }  // "lautfm-" -> 7

CatalogAddition lautfmAddition(const LautfmStation& s, int listeners) {
  CatalogAddition a;
  a.id = "lautfm-" + s.name;
  std::string title = cleanText(s.title.empty() ? s.name : s.title);
  a.name = icontains(title, "laut") ? title : title + " (laut.fm)";
  a.url = s.url;
  a.homepage = s.page.empty() ? "https://laut.fm/" + s.name : s.page;
  a.favicon = s.image;
  a.tags = genreTags(s.genres, false);
  a.codec = "MP3";
  a.rank = listeners;
  std::string place;
  for (auto& part : split(s.location, ','))
    if (part.find('@') == std::string::npos && !icontains(part, "http") && !icontains(part, "mail") && trim(part).size() <= 40)
      place += (place.empty() ? "" : " ") + trim(part);
  std::string words = s.name;
  for (auto& c : words)
    if (c == '-' || c == '_') c = ' ';
  a.search = toLower(words + " " + place + " laut.fm lautfm internet radio");
  return a;
}

CatalogAddition somaAddition(const SomaChannel& c) {
  CatalogAddition a;
  a.id = "somafm-" + c.id;
  a.name = cleanText(c.title.empty() ? c.id : c.title) + " (SomaFM)";
  a.url = c.playlists.empty() ? std::string() : c.playlists[0];
  a.homepage = "https://somafm.com/" + c.id + "/";
  a.favicon = c.image;
  a.tags = genreTags(split(c.genre, '|'), false);
  a.cc = "US";
  a.state = "California";
  a.codec = "MP3";
  a.bitrate = 128;
  a.rank = c.listeners;
  a.search = toLower(c.id + " somafm soma fm internet radio " + c.description).substr(0, 300);
  return a;
}

bool genericName(const std::string& name) {
  std::string n = lowerAscii(trim(name));
  static const char* const kGeneric[] = {"stream", "live", "radio", "online radio", "web radio", "webradio",
                                         "my radio", "autodj", "auto dj", "mount", "default", "untitled", "icecast",
                                         "shoutcast", "no name", "unnamed"};
  for (const char* g : kGeneric)
    if (n == g) return true;
  return startsWith(n, "icecast") || startsWith(n, "shoutcast");
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// the pieces

void setInternetScanFolder(const std::string& dir) {
  std::lock_guard<std::mutex> lk(folderMutex());
  folderPath() = dir;
}

std::string internetScanFolder() {
  {
    std::lock_guard<std::mutex> lk(folderMutex());
    if (!folderPath().empty()) return folderPath();
  }
  return platformAppDataDir();
}

bool isWeatherRadioStream(const std::string& url) { return offLimits(url); }

std::string ScanReport::summary() const {
  std::vector<std::string> parts;
  if (added) parts.push_back(format("added %d new station%s", added, added == 1 ? "" : "s"));
  if (restored) parts.push_back(format("put %d back on the list that %s streaming again", restored, restored == 1 ? "is" : "are"));
  if (moved) parts.push_back(format("moved %d to %s", moved, moved == 1 ? "a new stream address" : "new stream addresses"));
  std::string n = std::to_string(checked);
  for (int i = int(n.size()) - 3; i > 0; i -= 3) n.insert(size_t(i), ",");
  std::string s = "Checked " + n + " internet stream" + (checked == 1 ? "" : "s");
  if (parts.empty()) s += offAir ? "." : ": all still streaming where they were.";
  else {
    std::string list;
    for (size_t i = 0; i < parts.size(); ++i)
      list += (i == 0 ? "" : i + 1 == parts.size() ? " and " : ", ") + parts[i];
    s += ": " + list + ".";
  }
  if (offAir)
    s += format(" %d that %s on the air this time %s on the list, in case %s back.", offAir,
                offAir == 1 ? "wasn't" : "weren't", offAir == 1 ? "stays" : "stay", offAir == 1 ? "it comes" : "they come");
  if (cancelled) s += " The scan was stopped before it finished.";
  if (!unanswered.empty()) {
    std::string who;
    for (size_t i = 0; i < unanswered.size(); ++i)
      who += (i == 0 ? "" : i + 1 == unanswered.size() ? " and " : ", ") + unanswered[i];
    if (!who.empty() && who[0] >= 'a' && who[0] <= 'z') who[0] = char(who[0] - 'a' + 'A');  // "The Icecast..."
    s += " " + who + " didn't answer, so " + (unanswered.size() == 1 ? "its" : "their") +
         " stations were left as they were.";
  }
  return s;
}

bool parseLautfmStations(const std::string& json, std::vector<LautfmStation>& out) {
  out.clear();
  Json j = Json::parse(json);
  std::vector<const Json*> items;
  if (j.isArray()) {
    for (auto& e : j.elements()) items.push_back(&e);
  } else if (j.isObject()) {
    items.push_back(&j);
  } else {
    return false;
  }
  for (const Json* e : items) {
    LautfmStation s;
    s.name = trim((*e)["name"].str());
    if (!validLautfmName(s.name)) continue;
    s.title = cleanText((*e)["display_name"].str());
    s.url = trim((*e)["stream_url"].str());
    s.page = trim((*e)["page_url"].str());
    s.image = trim((*e)["images"]["station_120x120"].str());
    s.location = cleanText((*e)["location"].str());
    for (auto& g : (*e)["genres"].elements())
      if (!g.str().empty()) s.genres.push_back(g.str());
    s.active = (*e)["active"].isNull() ? true : (*e)["active"].boolean(true);
    if (!startsWith(s.url, "http")) continue;
    out.push_back(std::move(s));
  }
  return true;
}

bool parseLautfmListeners(const std::string& json, std::map<std::string, int>& out) {
  out.clear();
  Json j = Json::parse(json);
  if (!j.isObject()) return false;
  for (auto& kv : j.items())
    if (validLautfmName(kv.first)) out[kv.first] = std::max(0, kv.second.integer());
  return true;
}

bool parseSomaChannels(const std::string& json, std::vector<SomaChannel>& out) {
  out.clear();
  Json j = Json::parse(json);
  if (!j["channels"].isArray()) return false;
  for (auto& c : j["channels"].elements()) {
    SomaChannel ch;
    ch.id = trim(c["id"].str());
    if (!validLautfmName(ch.id)) continue;  // the same rule: lower-case letters, digits, - and _
    ch.title = cleanText(c["title"].str());
    ch.genre = cleanText(c["genre"].str());
    ch.image = trim(c["image"].str());
    ch.description = cleanText(c["description"].str());
    ch.listeners = std::atoi(c["listeners"].str("0").c_str());
    struct P {
      std::string url, format, quality;
    };
    std::vector<P> ps;
    for (auto& p : c["playlists"].elements())
      if (startsWith(p["url"].str(), "http")) ps.push_back({p["url"].str(), lowerAscii(p["format"].str()), lowerAscii(p["quality"].str())});
    std::stable_sort(ps.begin(), ps.end(), [](const P& a, const P& b) {
      auto score = [](const P& p) { return (p.format == "mp3" ? 0 : p.format == "aac" ? 2 : 4) + (p.quality == "highest" ? 0 : 1); };
      return score(a) < score(b);
    });
    for (auto& p : ps) ch.playlists.push_back(p.url);
    if (!ch.playlists.empty()) out.push_back(std::move(ch));
  }
  return true;
}

bool parseIcecastDirectory(const std::string& xml, std::vector<IcecastEntry>& out) {
  out.clear();
  if (xml.find("<directory") == std::string::npos) return false;
  size_t pos = 0;
  for (;;) {
    size_t a = xml.find("<entry>", pos);
    if (a == std::string::npos) break;
    size_t b = xml.find("</entry>", a);
    if (b == std::string::npos) break;
    std::string block = xml.substr(a, b - a);
    pos = b + 8;
    IcecastEntry e;
    e.name = collapseSpaces(cleanText(xmlField(block, "server_name")));
    e.url = trim(xmlField(block, "listen_url"));
    e.type = trim(xmlField(block, "server_type"));
    e.genre = collapseSpaces(cleanText(xmlField(block, "genre")));
    e.bitrate = std::atoi(xmlField(block, "bitrate").c_str());
    if (e.name.empty() || !(startsWith(e.url, "http://") || startsWith(e.url, "https://"))) continue;
    if (offLimits(e.url)) continue;
    out.push_back(std::move(e));
  }
  return true;
}

bool looksInternetOnly(const std::string& name, const std::string& genre) {
  std::string n = trim(name);
  if (n.empty() || genericName(n)) return false;
  std::vector<std::string> words = wordsOf(n);
  std::vector<std::string> lower;
  for (auto& w : words) lower.push_back(lowerAscii(w));
  for (auto& w : words) {
    if (looksLikeCallLetters(w)) return false;  // KISS, WLLD, CKOI: call letters (in capitals only)
    if (w == "AM" || w == "MW" || w == "DAB" || w == "UKW") return false;
  }
  for (const char* w : {"fm", "mhz", "fire", "ems", "atc", "rail", "ham", "noaa", "wx", "test", "demo"})
    if (hasWord(lower, w)) return false;
  if (hasFrequency(n)) return false;
  std::string l = lowerAscii(n), g = lowerAscii(genre);
  static const char* const kNot[] = {"scanner", "police", "policia", ("polic\xC3\xAD" "a"), "sheriff", "dispatch",
                                     "public safety", "air traffic", "aviation", "artcc", "tower", "railroad",
                                     "railway", "amateur radio", "repeater", "skywarn", "weather radio", "marine",
                                     "testing", "encoder", "default stream", "unspecified name", "my station name",
                                     "this is my server name", "no name", "server name", "mb studio", "mb recaster",
                                     "radioboss stream", "radiocaster stream", "instreamer", "opticodec", "autodj",
                                     "auto dj"};
  for (const char* k : kNot)
    if (l.find(k) != std::string::npos) return false;
  for (const char* k : {"scanner", "police", "fire", "weather", "ham radio", "aviation", "rail"})
    if (g.find(k) != std::string::npos) return false;
  return true;
}

std::string genreTags(const std::vector<std::string>& words, bool freeText) {
  std::vector<std::string> tags;
  const auto& allowed = freeTextTags();
  auto addTag = [&](const std::string& t) {
    if (t.empty() || t.size() > 30 || tags.size() >= 6) return;
    if (freeText && !allowed.count(t)) return;
    if (std::find(tags.begin(), tags.end(), t) == tags.end()) tags.push_back(t);
  };
  for (auto& raw : words) {
    std::string w = collapseSpaces(toLower(trim(raw)));
    if (w.empty()) continue;
    std::vector<std::string> parts;
    for (auto& p : split(fixTag(w), ',')) parts.push_back(trim(p));
    bool allKnown = true;
    for (auto& p : parts)
      if (!p.empty() && !allowed.count(p)) allKnown = false;
    if (freeText && !allKnown) {  // free text: the words (and word pairs) that are genres
      std::vector<std::string> ws;
      std::string cur;
      for (char c : w) {
        if (c == ' ' || c == '_' || c == '-') {
          if (!cur.empty()) ws.push_back(cur);
          cur.clear();
        } else {
          cur += c;
        }
      }
      if (!cur.empty()) ws.push_back(cur);
      for (size_t i = 0; i < ws.size(); ++i) {
        if (i + 1 < ws.size()) addTag(fixTag(ws[i] + " " + ws[i + 1]));
        addTag(fixTag(ws[i]));
      }
      continue;
    }
    for (auto& p : parts) addTag(p);
  }
  return join(tags, ",");
}

bool probeStream(const std::string& url, std::string& codec, int& bitrate, std::string& err,
                 const std::atomic<bool>* cancel) {
  codec.clear();
  bitrate = 0;
  if (offLimits(url)) {
    err = "weather radio streams aren't tried";
    return false;
  }
  StreamSource src;
  if (!src.open(url, "", cancel, err)) {
    if (err.empty()) err = "it didn't answer";
    return false;
  }
  if (src.codec() == Codec::Unknown) {
    err = "its sound isn't MP3, AAC or Ogg Vorbis";
    return false;
  }
  codec = codecLabel(src.codec());
  if (src.icyBitrate() > 0 && src.icyBitrate() < 2000) bitrate = src.icyBitrate();
  uint8_t buf[4096];
  int total = 0;
  int64_t until = monoMs() + 8000;
  while (total < 4096 && monoMs() < until && !(cancel && cancel->load())) {
    bool disc = false;
    int n = src.read(buf, (int)sizeof buf, disc);
    if (n <= 0) break;
    total += n;
  }
  src.cancel();
  if (total < 1024) {
    err = "no sound came";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------
// the scan

namespace {

struct Scan {
  const ScanOptions& opt;
  ScanReport& r;
  const std::atomic<bool>& cancel;
  const std::function<void(const std::string&)>& progress;
  int probes = 0;

  void say(const std::string& s) {
    if (progress) progress(s);
  }

  bool probe(const std::string& url) {
    if (probes >= opt.maxProbes) return true;  // out of tries this time: counts as fine (tried next time)
    ++probes;
    std::string codec, err;
    int br = 0;
    bool ok = probeStream(url, codec, br, err, &cancel);
    pauseFor(400, cancel);
    return ok;
  }

  void lautfm() {
    say("Asking laut.fm which stations are on the air...");
    std::string body, err;
    int status = 0;
    std::map<std::string, int> listeners;
    if (!fetch(std::string(kLautfmApi) + "/listeners", body, err, status, 8u << 20, &cancel) ||
        !parseLautfmListeners(body, listeners) || listeners.size() < 2000) {
      logf("scanner: laut.fm listeners: %s (%d stations)", err.c_str(), (int)listeners.size());
      if (!cancel.load()) r.unanswered.push_back("laut.fm");
      return;
    }
    r.anyAnswered = true;
    std::vector<InternetStream> mine;
    for (auto& s : catalogInternetStreams())
      if (internetSourceOf(s.id) == "lautfm") mine.push_back(s);
    std::map<std::string, int> ranks;
    std::vector<InternetStream> missing;
    std::set<std::string> listed;
    for (auto& s : mine) {
      std::string name = s.id.substr((size_t)idSuffixStart("lautfm"));
      listed.insert(name);
      ++r.checked;
      auto it = listeners.find(name);
      if (it != listeners.end()) ranks[s.id] = it->second;
      else missing.push_back(s);
    }
    catalogSetRanks(ranks);
    // Stations no longer counted: look each up for a new address. One that's gone or switched off stays.
    int lookups = 0;
    for (auto& s : missing) {
      if (cancel.load() || lookups >= opt.maxLookups) break;
      std::string name = s.id.substr((size_t)idSuffixStart("lautfm"));
      if (!validLautfmName(name)) continue;
      ++lookups;
      say("Looking up " + s.name + " at laut.fm...");
      std::string b, e;
      int st = 0;
      bool got = fetch(std::string(kLautfmApi) + "/station/" + name, b, e, st, 1u << 20, &cancel);
      pauseFor(300, cancel);
      std::vector<LautfmStation> v;
      if ((!got && st == 404) || (got && parseLautfmStations(b, v) && !v.empty() && !v[0].active)) {
        ++r.offAir;
      } else if (got && !v.empty() && !v[0].url.empty() && v[0].url != s.url) {
        catalogMove(s.id, v[0].url);
        ++r.moved;
        r.movedIds.push_back(s.id);
      }
    }
    // Stations people are listening to that aren't on the list: add them (and put back ones taken off).
    std::vector<std::pair<int, std::string>> fresh;
    for (auto& kv : listeners) {
      if (kv.second < 1 || listed.count(kv.first)) continue;
      std::string id = "lautfm-" + kv.first;
      if (catalogIsRemoved(id)) {
        catalogRestore(id);
        ++r.restored;
        continue;
      }
      if (!catalogKnowsId(id)) fresh.push_back({kv.second, kv.first});
    }
    std::stable_sort(fresh.begin(), fresh.end(), [](const std::pair<int, std::string>& a, const std::pair<int, std::string>& b) {
      return a.first > b.first;
    });
    if ((int)fresh.size() > opt.maxNewLautfm) fresh.resize((size_t)opt.maxNewLautfm);
    for (size_t i = 0; i < fresh.size() && !cancel.load(); i += 50) {
      std::string names;
      for (size_t k = i; k < std::min(fresh.size(), i + 50); ++k) names += (names.empty() ? "" : ",") + fresh[k].second;
      say(format("Adding new laut.fm stations (%d of %d)...", (int)std::min(fresh.size(), i + 50), (int)fresh.size()));
      std::string b, e;
      int st = 0;
      std::vector<LautfmStation> v;
      if (fetch(std::string(kLautfmApi) + "/stations/" + names, b, e, st, 8u << 20, &cancel) && parseLautfmStations(b, v)) {
        for (auto& s : v) {
          if (!s.active || s.url.empty()) continue;
          auto it = listeners.find(s.name);
          catalogAdd(lautfmAddition(s, it != listeners.end() ? it->second : 0));
          ++r.added;
        }
      }
      if (!pauseFor(800, cancel)) break;
    }
  }

  void somafm() {
    say("Asking SomaFM for its channels...");
    std::string body, err;
    int status = 0;
    std::vector<SomaChannel> channels;
    if (!fetch(kSomaChannels, body, err, status, 4u << 20, &cancel) || !parseSomaChannels(body, channels) ||
        channels.size() < 10) {
      logf("scanner: SomaFM: %s (%d channels)", err.c_str(), (int)channels.size());
      if (!cancel.load()) r.unanswered.push_back("SomaFM");
      return;
    }
    r.anyAnswered = true;
    std::map<std::string, const SomaChannel*> byId;
    for (auto& c : channels) byId["somafm-" + c.id] = &c;
    std::vector<InternetStream> mine;
    for (auto& s : catalogInternetStreams())
      if (internetSourceOf(s.id) == "somafm") mine.push_back(s);
    std::map<std::string, int> ranks;
    std::set<std::string> listed;
    for (auto& s : mine) {
      ++r.checked;
      listed.insert(s.id);
      auto it = byId.find(s.id);
      if (it == byId.end()) {  // not on SomaFM's list now: it stays, in case it comes back
        ++r.offAir;
        continue;
      }
      ranks[s.id] = it->second->listeners;
      const auto& pl = it->second->playlists;
      if (std::find(pl.begin(), pl.end(), s.url) == pl.end()) {
        catalogMove(s.id, pl[0]);
        ++r.moved;
        r.movedIds.push_back(s.id);
      }
    }
    catalogSetRanks(ranks);
    for (auto& c : channels) {
      std::string id = "somafm-" + c.id;
      if (listed.count(id)) continue;
      bool wasRemoved = catalogIsRemoved(id);
      catalogAdd(somaAddition(c));  // a new channel, or one listed again
      if (wasRemoved) ++r.restored;
      else ++r.added;
    }
  }

  void icecast() {
    say("Downloading the Icecast directory's list...");
    std::string body, err;
    int status = 0;
    std::vector<IcecastEntry> all;
    if (!fetch(kIcecastList, body, err, status, 48u << 20, &cancel) || !parseIcecastDirectory(body, all) || all.size() < 1000) {
      logf("scanner: Icecast directory: %s (%d streams)", err.c_str(), (int)all.size());
      if (!cancel.load()) r.unanswered.push_back("the Icecast directory");
      return;
    }
    body.clear();
    body.shrink_to_fit();
    r.anyAnswered = true;
    auto byKey = icecastByKey(all);
    saveIcecastIndex(byKey);
    CatalogScanInfo info = catalogScanInfo();
    info.lastIcecast = unixSeconds();
    catalogSetScanInfo(info);
    std::set<std::string> listedUrls;
    for (auto& e : all) listedUrls.insert(e.url);
    std::vector<InternetStream> mine;
    for (auto& s : catalogInternetStreams()) {
      if (internetSourceOf(s.id) != "icecast") continue;
      if (offLimits(s.url)) {  // weather radio under another name, found here before: off this list, quietly
        catalogRemove(s.id);
        continue;
      }
      mine.push_back(s);
    }
    std::set<std::string> listedKeys;
    for (auto& s : mine) {
      ++r.checked;
      std::string key = s.id.substr((size_t)idSuffixStart("icecast"));
      listedKeys.insert(key);
      if (listedUrls.count(s.url)) continue;  // the directory lists it: on the air
      auto it = byKey.find(key);
      bool movedIt = false;
      if (it != byKey.end()) {  // the same station at another address
        for (auto& u : it->second) {
          if (cancel.load() || probes >= opt.maxProbes) break;
          say("Trying " + s.name + " at its new address...");
          if (probe(u)) {
            catalogMove(s.id, u);
            ++r.moved;
            r.movedIds.push_back(s.id);
            movedIt = true;
            break;
          }
        }
      }
      if (!movedIt) ++r.offAir;  // not on the directory now: it stays, in case it comes back
    }
    // New streams in the directory: up to a limit each time, each tried first.
    std::map<std::string, std::set<std::string>> hostsPerName;
    for (auto& e : all) {
      UrlParts u;
      if (parseUrl(e.url, u)) hostsPerName[lowerAscii(e.name)].insert(u.host);
    }
    int added = 0;
    std::set<std::string> tried;
    for (auto& e : all) {
      if (cancel.load() || added >= opt.maxNewIcecast || probes >= opt.maxProbes) break;
      if (!playableType(e.type)) continue;
      std::string key = icecastNameKey(e.name);
      if (key.empty() || listedKeys.count(key) || tried.count(key)) continue;
      tried.insert(key);
      std::string id = "icecast-" + key;
      if (catalogKnowsId(id)) {
        std::string url = byKey[key].empty() ? e.url : byKey[key][0];
        if (catalogIsRemoved(id) && probe(url)) {  // taken off once, streaming again
          catalogRestore(id);
          catalogMove(id, url);
          ++r.restored;
        }
        continue;
      }
      if (!looksInternetOnly(e.name, e.genre) || hostsPerName[lowerAscii(e.name)].size() >= 3) continue;
      std::string url = byKey[key].empty() ? e.url : byKey[key][0];
      say("Trying a new stream, " + e.name + "...");
      std::string codec, perr;
      int br = 0;
      ++probes;
      bool ok = probeStream(url, codec, br, perr, &cancel);
      pauseFor(400, cancel);
      if (!ok) continue;
      CatalogAddition a;
      a.id = id;
      a.name = e.name;
      a.url = url;
      a.tags = genreTags(split(e.genre, ','), true);
      a.codec = codec;
      a.bitrate = br > 0 ? br : (e.bitrate > 0 && e.bitrate < 2000 ? e.bitrate : 0);
      a.search = toLower("icecast internet radio " + e.genre).substr(0, 200);
      catalogAdd(a);
      ++added;
      ++r.added;
    }
  }
};

}  // namespace

bool scanInternetStreams(const ScanOptions& opt, ScanReport& r, const std::atomic<bool>& cancel,
                         const std::function<void(const std::string&)>& progress) {
  r = ScanReport();
  Scan s{opt, r, cancel, progress};
  s.somafm();
  if (!cancel.load()) s.lautfm();
  if (!cancel.load() && opt.icecastList) s.icecast();
  r.cancelled = cancel.load();
  logf("scanner: %s", r.summary().c_str());
  return r.anyAnswered;
}

bool relinkInternetStream(const Station& st, Station& out, std::string& err) {
  std::string source = internetSourceOf(st.uuid);
  if (source.empty()) return false;
  std::string id = st.uuid.substr(std::strlen(kCatalogUuidPrefix));
  std::string current = catalogStreamUrl(id);
  if (current.empty()) current = st.url;
  std::atomic<bool> never{false};
  auto movedTo = [&](const std::string& url) {
    catalogMove(id, url);
    Station s;
    if (!catalogStation(st.uuid, s)) {
      s = st;
      s.url = url;
    }
    s.urlResolved.clear();
    out = s;
    return true;
  };
  // Only a new address: nothing comes off the list for being down, however its source answers.
  std::string body;
  int status = 0;
  if (source == "lautfm") {
    std::string name = id.substr((size_t)idSuffixStart(source));
    if (!validLautfmName(name)) return false;
    if (!fetch(std::string(kLautfmApi) + "/station/" + name, body, err, status, 1u << 20, &never)) return false;
    std::vector<LautfmStation> v;
    if (!parseLautfmStations(body, v) || v.empty() || !v[0].active) return false;
    if (!v[0].url.empty() && v[0].url != current) return movedTo(v[0].url);
    return false;
  }
  if (source == "somafm") {
    std::vector<SomaChannel> channels;
    if (!fetch(kSomaChannels, body, err, status, 4u << 20, &never) || !parseSomaChannels(body, channels) ||
        channels.size() < 10)
      return false;
    std::string cid = id.substr((size_t)idSuffixStart(source));
    for (auto& c : channels) {
      if (c.id != cid) continue;
      if (std::find(c.playlists.begin(), c.playlists.end(), current) == c.playlists.end()) return movedTo(c.playlists[0]);
      return false;
    }
    return false;
  }
  if (source == "icecast") {
    // Can the directory be reached? If not, the internet may be down here: nothing can be told.
    if (!fetch(kIcecastHome, body, err, status, 2u << 20, &never)) return false;
    std::string key = id.substr((size_t)idSuffixStart(source));
    std::string codec, perr;
    int br = 0;
    for (auto& u : cachedIcecastUrls(key))
      if (u != current && probeStream(u, codec, br, perr, &never)) return movedTo(u);
    return false;
  }
  return false;
}

}  // namespace wd
