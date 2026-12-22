// Favorites, recently played and settings, stored as library.json.
#include "library.h"

#include <algorithm>

#include "common.h"

namespace wd {

static Json adjToJson(const Adjustments& a) {
  Json j = Json::object();
  j.set("reception", a.reception);
  j.set("tone", a.tone);
  j.set("bass", a.bass);
  j.set("noise", a.noise);
  j.set("drive", a.drive);
  j.set("room", a.room);
  j.set("battery", a.battery);
  return j;
}

static Adjustments adjFromJson(const Json& j) {
  Adjustments a;
  auto clampf = [](double v, double lo, double hi) { return (float)std::max(lo, std::min(hi, v)); };
  a.reception = clampf(j["reception"].num(a.reception), 0, 1);
  a.tone = clampf(j["tone"].num(0), -1, 1);
  a.bass = clampf(j["bass"].num(0), -1, 1);
  a.noise = clampf(j["noise"].num(0), -1, 1);
  a.drive = clampf(j["drive"].num(0), -1, 1);
  a.room = std::max(-1, std::min((int)Room::Count - 1, j["room"].integer(-1)));
  a.battery = std::max(0, std::min(2, j["battery"].integer(0)));
  return a;
}

bool Library::load(const std::string& dir, std::string& err) {
  path_ = pathJoin(dir, "library.json");
  std::string text;
  if (!readFile(path_, text)) return true;  // first run
  std::string perr;
  Json j = Json::parse(text, &perr);
  if (!j.isObject()) {
    // keep the damaged file for inspection, start fresh
    writeFileAtomic(path_ + ".damaged", text);
    err = "Your saved favorites file couldn't be read (" + perr + "). A copy was kept as library.json.damaged.";
    return false;
  }
  favorites.clear();
  for (auto& f : j["favorites"].elements()) {
    Favorite fav;
    fav.station = Station::fromJson(f);
    if (fav.station.empty()) continue;
    fav.customName = cleanText(f["customName"].str());
    fav.added = f["added"].i64();
    fav.note = f["note"].str();
    favorites.push_back(fav);
  }
  recents.clear();
  for (auto& r : j["recents"].elements()) {
    Station s = Station::fromJson(r);
    if (!s.empty()) recents.push_back(s);
  }
  const Json& sj = j["settings"];
  Settings d;
  Settings& s = settings;
  s.volume = (float)std::max(0.0, std::min(1.0, sj["volume"].num(d.volume)));
  s.muted = sj["muted"].boolean(false);
  s.profileId = sj["profileId"].str(d.profileId);
  if (!findProfile(s.profileId)) s.profileId = kOriginalProfileId;
  s.bypass = sj["bypass"].boolean(false);
  s.adjustments.clear();
  for (auto& kv : sj["adjustments"].items()) s.adjustments.emplace_back(kv.first, adjFromJson(kv.second));
  s.startup = sj["startup"].integer(d.startup) == Settings::AutoResume ? Settings::AutoResume : Settings::ShowResume;
  s.announceTitles = sj["announceTitles"].boolean(d.announceTitles);
  s.announceStatus = sj["announceStatus"].boolean(d.announceStatus);
  s.tuningSounds = sj["tuningSounds"].boolean(d.tuningSounds);
  s.bufferMs = std::max(1000, std::min(15000, sj["bufferMs"].integer(d.bufferMs)));
  s.autoReconnect = sj["autoReconnect"].boolean(d.autoReconnect);
  s.checkFavoritesAtStart = sj["checkFavoritesAtStart"].boolean(d.checkFavoritesAtStart);
  s.scanInternetStreams = sj["scanInternetStreams"].boolean(d.scanInternetStreams);
  s.homeCountry = sj["homeCountry"].str();
  s.homeState = sj["homeState"].str();
  s.mainsHz = sj["mainsHz"].integer(0);
  if (s.mainsHz != 50 && s.mainsHz != 60) s.mainsHz = 0;
  s.hideBroken = sj["hideBroken"].boolean(d.hideBroken);
  s.recordWhat = std::max(0, std::min(2, (int)sj["recordWhat"].integer(d.recordWhat)));
  s.recordFormat = std::max(0, std::min(2, (int)sj["recordFormat"].integer(d.recordFormat)));
  s.recordKbps = (int)sj["recordKbps"].integer(d.recordKbps);
  if (s.recordKbps != 96 && s.recordKbps != 128 && s.recordKbps != 160 && s.recordKbps != 192) s.recordKbps = 192;
  s.recordFolder = sj["recordFolder"].str();
  s.recordKeepGoing = sj["recordKeepGoing"].boolean(d.recordKeepGoing);
  s.recordSplitBySong = sj["recordSplitBySong"].boolean(d.recordSplitBySong);
  s.playableOnly = sj["playableOnly"].boolean(d.playableOnly);
  s.theme = std::max(0, std::min(2, sj["theme"].integer(0)));
  s.speakAloud = sj["speakAloud"].boolean(d.speakAloud);
  s.showMeters = sj["showMeters"].boolean(d.showMeters);
  s.windowFrame = sj["windowFrame"].str();
  s.lastPage = sj["lastPage"].str();
  touch();
  return true;
}

bool Library::save() {
  if (path_.empty()) return false;
  Json j = Json::object();
  j.set("format", 1);
  j.set("app", std::string(kAppName) + " " + kAppVersion);
  Json favs = Json::array();
  for (auto& f : favorites) {
    Json fj = f.station.toJson();
    fj.set("customName", f.customName);
    fj.set("added", f.added);
    fj.set("note", f.note);
    favs.push(fj);
  }
  j.set("favorites", favs);
  Json rec = Json::array();
  for (auto& r : recents) rec.push(r.toJson());
  j.set("recents", rec);
  const Settings& s = settings;
  Json sj = Json::object();
  sj.set("volume", s.volume);
  sj.set("muted", s.muted);
  sj.set("profileId", s.profileId);
  sj.set("bypass", s.bypass);
  Json adj = Json::object();
  for (auto& kv : s.adjustments) adj.set(kv.first, adjToJson(kv.second));
  sj.set("adjustments", adj);
  sj.set("startup", s.startup);
  sj.set("announceTitles", s.announceTitles);
  sj.set("announceStatus", s.announceStatus);
  sj.set("tuningSounds", s.tuningSounds);
  sj.set("bufferMs", s.bufferMs);
  sj.set("autoReconnect", s.autoReconnect);
  sj.set("checkFavoritesAtStart", s.checkFavoritesAtStart);
  sj.set("scanInternetStreams", s.scanInternetStreams);
  sj.set("homeCountry", s.homeCountry);
  sj.set("homeState", s.homeState);
  sj.set("mainsHz", s.mainsHz);
  sj.set("hideBroken", s.hideBroken);
  sj.set("recordWhat", s.recordWhat);
  sj.set("recordFormat", s.recordFormat);
  sj.set("recordKbps", s.recordKbps);
  sj.set("recordFolder", s.recordFolder);
  sj.set("recordKeepGoing", s.recordKeepGoing);
  sj.set("recordSplitBySong", s.recordSplitBySong);
  sj.set("playableOnly", s.playableOnly);
  sj.set("theme", s.theme);
  sj.set("speakAloud", s.speakAloud);
  sj.set("showMeters", s.showMeters);
  sj.set("windowFrame", s.windowFrame);
  sj.set("lastPage", s.lastPage);
  j.set("settings", sj);
  bool ok = writeFileAtomic(path_, j.dump(true));
  if (!ok) logf("library: couldn't save %s", path_.c_str());
  return ok;
}

static bool sameStation(const Station& a, const Station& b) {
  if (!a.uuid.empty() || !b.uuid.empty()) return a.uuid == b.uuid;
  return !a.key().empty() && a.key() == b.key();
}

int Library::findFavorite(const Station& s) const {
  for (size_t i = 0; i < favorites.size(); ++i)
    if (sameStation(favorites[i].station, s)) return (int)i;
  return -1;
}

void Library::addFavorite(const Station& s) {
  if (s.empty() || isFavorite(s)) return;
  Favorite f;
  f.station = s;
  f.added = unixSeconds();
  favorites.push_back(f);
  touch();
}

bool Library::removeFavorite(const Station& s) {
  int i = findFavorite(s);
  if (i < 0) return false;
  favorites.erase(favorites.begin() + i);
  touch();
  return true;
}

void Library::moveFavorite(int index, int delta) {
  int j = index + delta;
  if (index < 0 || index >= (int)favorites.size() || j < 0 || j >= (int)favorites.size()) return;
  std::swap(favorites[(size_t)index], favorites[(size_t)j]);
  touch();
}

void Library::renameFavorite(int index, const std::string& name) {
  if (index < 0 || index >= (int)favorites.size()) return;
  std::string n = cleanText(name);
  favorites[(size_t)index].customName = (n == favorites[(size_t)index].station.name) ? std::string() : n;
  touch();
}

void Library::notePlayed(const Station& s) {
  if (s.empty()) return;
  for (size_t i = 0; i < recents.size(); ++i)
    if (sameStation(recents[i], s)) {
      recents.erase(recents.begin() + (long)i);
      break;
    }
  recents.insert(recents.begin(), s);
  if (recents.size() > 50) recents.resize(50);
  touch();
}

Station Library::lastStation() const { return recents.empty() ? Station() : recents.front(); }

std::string Library::displayName(const Station& s) const {
  int i = findFavorite(s);
  if (i >= 0) return favorites[(size_t)i].displayName();
  return s.name;
}

bool Library::applyStationUpdate(const std::string& oldKey, const Station& updated, const std::string& note) {
  bool changed = false;
  for (auto& f : favorites) {
    if (f.station.key() == oldKey || (!updated.uuid.empty() && f.station.uuid == updated.uuid)) {
      // keep the user's own name; a renamed station keeps its old name as the custom name only if
      // the user had set one
      f.station = updated;
      f.note = note;
      changed = true;
    }
  }
  for (auto& r : recents) {
    if (r.key() == oldKey || (!updated.uuid.empty() && r.uuid == updated.uuid)) {
      r = updated;
      changed = true;
    }
  }
  if (changed) touch();
  return changed;
}

Adjustments Library::adjustmentsFor(const std::string& profileId) const {
  for (auto& kv : settings.adjustments)
    if (kv.first == profileId) return kv.second;
  return Adjustments();
}

void Library::setAdjustmentsFor(const std::string& profileId, const Adjustments& a) {
  for (auto it = settings.adjustments.begin(); it != settings.adjustments.end(); ++it) {
    if (it->first == profileId) {
      if (a == Adjustments())
        settings.adjustments.erase(it);
      else
        it->second = a;
      return;
    }
  }
  if (!(a == Adjustments())) settings.adjustments.emplace_back(profileId, a);
}

}  // namespace wd
