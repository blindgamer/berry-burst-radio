// Berry Burst Radio for Windows — station list pages: Favorites, Recently Played, Search, Popular Worldwide,
// Trending Now, Near Me, HD Radio, Countries, Genres and Languages.
#include "ui.h"
#include "catalog.h"

#include <algorithm>
#include <set>

namespace wdw {
namespace {

constexpr UINT_PTR kFilterTimer = 1;  // a filter popup changed: search again shortly
constexpr UINT_PTR kFacetTimer = 2;   // the facet list selection changed: load its stations shortly

enum class Kind { Favorites, Recent, Search, Popular, Trending, Near, Hd, Internet, Countries, Genres, Languages };

Kind kindFor(const std::string& id) {
  if (id == "favorites") return Kind::Favorites;
  if (id == "recent") return Kind::Recent;
  if (id == "search") return Kind::Search;
  if (id == "popular") return Kind::Popular;
  if (id == "trending") return Kind::Trending;
  if (id == "near") return Kind::Near;
  if (id == "hd") return Kind::Hd;
  if (id == "internet") return Kind::Internet;
  if (id == "countries") return Kind::Countries;
  if (id == "genres") return Kind::Genres;
  return Kind::Languages;
}

std::string pageTitle(const std::string& id) {
  for (auto& p : wd::pages())
    if (id == p.id) return p.title;
  return id;
}

std::string countText(size_t n) { return n == 1 ? std::string("1 station") : wd::format("%d stations", (int)n); }

const wchar_t* kSortNames[] = {L"Most popular", L"Trending", L"Most votes", L"Name", L"Recently updated", L"Best quality"};
const wd::SearchQuery::Order kSortOrders[] = {wd::SearchQuery::Order::Popular, wd::SearchQuery::Order::Trending,
                                              wd::SearchQuery::Order::Votes,   wd::SearchQuery::Order::Name,
                                              wd::SearchQuery::Order::RecentlyChanged, wd::SearchQuery::Order::Bitrate};

}  // namespace

class StationListPage : public Page {
 public:
  StationListPage(App& a, const std::string& id) : Page(a, id), kind_(kindFor(id)) {}

  bool directoryList() const { return kind_ != Kind::Favorites && kind_ != Kind::Recent; }
  bool facetPage() const {
    return kind_ == Kind::Countries || kind_ == Kind::Genres || kind_ == Kind::Languages || kind_ == Kind::Internet;
  }

  // ---- building ----------------------------------------------------------------------------

  void build() override {
    title_ = addStatic(u16(pageTitle(id_)), FR_TITLE);
    subtitle_ = addStatic(L"", FR_BODY);
    markSecondary(subtitle_);

    if (kind_ == Kind::Search) {
      nameLabel_ = addStatic(L"Station name", FR_BODY);
      nameEdit_ = addEdit(L"Station name", L"For example: jazz, BBC, KEXP");
      searchBtn_ = addButton(L"Search", true);
      countryLabel_ = addStatic(L"Country", FR_BODY);
      countryCombo_ = addCombo(L"Country");
      stateLabel_ = addStatic(L"State or region", FR_BODY);
      stateCombo_ = addCombo(L"State or region");
      genreLabel_ = addStatic(L"Genre", FR_BODY);
      genreCombo_ = addCombo(L"Genre");
      langLabel_ = addStatic(L"Language", FR_BODY);
      langCombo_ = addCombo(L"Language");
      sortLabel_ = addStatic(L"Sort by", FR_BODY);
      sortCombo_ = addCombo(L"Sort by");
      hdCheck_ = addCheck(L"Only HD Radio stations");
      fillCombo(countryCombo_, {L"Any country"}, 0);
      fillCombo(stateCombo_, {L"Any state or region"}, 0);
      EnableWindow(stateCombo_, FALSE);
      fillCombo(genreCombo_, {L"Any genre"}, 0);
      fillCombo(langCombo_, {L"Any language"}, 0);
      fillCombo(sortCombo_, std::vector<std::wstring>(std::begin(kSortNames), std::end(kSortNames)), 0);
    } else if (kind_ == Kind::Near) {
      countryLabel_ = addStatic(L"Country", FR_BODY);
      countryCombo_ = addCombo(L"Country");
      stateLabel_ = addStatic(L"State or region", FR_BODY);
      stateCombo_ = addCombo(L"State or region");
      fillCombo(countryCombo_, {u16(app_.countryName(app_.core.homeCountry()))}, 0);
      fillCombo(stateCombo_, {L"Whole country"}, 0);
      EnableWindow(stateCombo_, FALSE);
    } else if (kind_ == Kind::Hd) {
      stateLabel_ = addStatic(L"United States", FR_BODY);
      stateCombo_ = addCombo(L"State");
      fillCombo(stateCombo_, {L"All HD Radio stations"}, 0);
    } else if (facetPage()) {
      const wchar_t* what = kind_ == Kind::Countries ? L"Countries" : kind_ == Kind::Languages ? L"Languages" : L"Genres";
      filterLabel_ = addStatic(L"Filter", FR_BODY);
      filterEdit_ = addEdit(std::wstring(L"Filter ") + what, L"Type to filter");
      facetList_ = addList(kind_ == Kind::Internet ? L"Internet Radio genres" : what,
                           {kind_ == Kind::Countries ? L"Country" : kind_ == Kind::Languages ? L"Language" : L"Genre",
                            L"Stations"});
      if (kind_ == Kind::Countries) {
        stateLabel_ = addStatic(L"State or region", FR_BODY);
        stateCombo_ = addCombo(L"State or region");
        ShowWindow(stateLabel_, SW_HIDE);
        ShowWindow(stateCombo_, SW_HIDE);
      }
    }

    std::wstring listName;
    switch (kind_) {
      case Kind::Favorites: listName = L"Favorite stations"; break;
      case Kind::Recent: listName = L"Recently played stations"; break;
      case Kind::Search: listName = L"Search results"; break;
      default: listName = u16(pageTitle(id_)) + L" stations"; break;
    }
    list_ = addList(listName, {L"Name", L"Location", L"Genre", kind_ == Kind::Favorites ? L"Note" : L"Quality"});

    playBtn_ = addButton(L"Play");
    if (kind_ != Kind::Favorites) favBtn_ = addButton(L"Add to Favorites");
    detailsBtn_ = addButton(L"Details...");
    if (kind_ == Kind::Favorites) {
      upBtn_ = addButton(L"Move Up");
      downBtn_ = addButton(L"Move Down");
      renameBtn_ = addButton(L"Rename...");
      removeBtn_ = addButton(L"Remove");
      addAddrBtn_ = addButton(L"Add Station by Address...");  // a stream the lists don't have, such as your own
    }
    if (kind_ == Kind::Recent) clearBtn_ = addButton(L"Clear History");
    if (directoryList()) {
      moreBtn_ = addButton(L"Show More");
      retryBtn_ = addButton(L"Try Again");
      ShowWindow(moreBtn_, SW_HIDE);
      ShowWindow(retryBtn_, SW_HIDE);
    }
    updateSubtitle();
    updateButtons();
  }

  HWND firstFocus() override {
    if (kind_ == Kind::Search) return nameEdit_;
    if (facetPage()) return facetList_;
    return list_;
  }

  // ---- layout --------------------------------------------------------------------------------

  int layout(int W, int H) override {
    int M = S(24), x = M, right = std::max(x + S(420), W - M);
    int y = M;
    int th = measureTextHeight(title_, right - x);
    place(title_, x, y, right - x, th);
    y += th + S(6);
    int sh = measureTextHeight(subtitle_, right - x);
    place(subtitle_, x, y, right - x, sh);
    y += sh + S(18);
    int lineH = measureTextHeight(playBtn_, 100000);
    int rowH = S(30), labelW = S(118), gap = S(12);
    auto row = [&](HWND label, HWND ctl, int cx, int cw, int cy) {
      place(label, cx, cy + (rowH - lineH) / 2, labelW, lineH);
      place(ctl, cx + labelW + S(8), cy, std::max(S(80), cw - labelW - S(8)), S(320));
    };

    if (kind_ == Kind::Search) {
      int bw = buttonWidth(searchBtn_, S(96));
      int ew = std::min(S(420), right - x - labelW - S(8) - bw - gap);
      place(nameLabel_, x, y + (rowH - lineH) / 2, labelW, lineH);
      place(nameEdit_, x + labelW + S(8), y, std::max(S(120), ew), rowH);
      place(searchBtn_, x + labelW + S(8) + std::max(S(120), ew) + gap, y - S(1), bw, S(32));
      y += rowH + S(14);
      int colW = (right - x - S(24)) / 2;
      int x2 = x + colW + S(24);
      row(countryLabel_, countryCombo_, x, colW, y);
      row(stateLabel_, stateCombo_, x2, colW, y);
      y += rowH + S(10);
      row(genreLabel_, genreCombo_, x, colW, y);
      row(langLabel_, langCombo_, x2, colW, y);
      y += rowH + S(10);
      row(sortLabel_, sortCombo_, x, colW, y);
      place(hdCheck_, x2, y + (rowH - S(24)) / 2, std::min(colW, measureTextWidth(hdCheck_) + S(30)), S(24));
      y += rowH + S(18);
    } else if (kind_ == Kind::Near) {
      int colW = (right - x - S(24)) / 2;
      row(countryLabel_, countryCombo_, x, colW, y);
      row(stateLabel_, stateCombo_, x + colW + S(24), colW, y);
      y += rowH + S(18);
    } else if (kind_ == Kind::Hd) {
      row(stateLabel_, stateCombo_, x, std::min(right - x, S(460)), y);
      y += rowH + S(18);
    }

    // buttons: measure how many rows they need, then give the rest of the window to the list
    int listX = x, listW = right - x;
    if (facetPage()) {
      int fw = std::max(S(200), std::min(S(320), (right - x) * 3 / 10));
      listX = x + fw + S(24);
      listW = right - listX;
    }
    std::vector<HWND> buttons = {playBtn_,   favBtn_,    detailsBtn_, upBtn_,   downBtn_,  renameBtn_,
                                 removeBtn_, addAddrBtn_, clearBtn_,  moreBtn_, retryBtn_};
    int probe = flowButtons(buttons, listX, 0, listX + listW);
    int buttonsH = probe;
    int top = y;
    int stationsTop = top;
    if (kind_ == Kind::Countries && stateVisible_) stationsTop = top + rowH + S(12);
    int listBottom = std::max(stationsTop + S(240), H - M - buttonsH - S(16));
    if (facetPage()) {
      int fw = listX - S(24) - x;
      place(filterLabel_, x, top + (rowH - lineH) / 2, S(48), lineH);
      place(filterEdit_, x + S(56), top, fw - S(56), rowH);
      int facetTop = top + rowH + S(12);
      facetRect_ = {x, facetTop, x + fw, listBottom};
      place(facetList_, x, facetTop, fw, listBottom - facetTop);
      int cw = fw - GetSystemMetrics(SM_CXVSCROLL) - S(4);
      setListColumns(facetList_, {cw - S(84), S(84)});
      if (kind_ == Kind::Countries) row(stateLabel_, stateCombo_, listX, std::min(listW, S(460)), top);
    } else {
      facetRect_ = {0, 0, 0, 0};
    }
    listRect_ = {listX, stationsTop, listX + listW, listBottom};
    place(list_, listX, stationsTop, listW, listBottom - stationsTop);
    int cw = listW - GetSystemMetrics(SM_CXVSCROLL) - S(4);
    setListColumns(list_, {cw * 34 / 100, cw * 26 / 100, cw * 20 / 100, cw - cw * 34 / 100 - cw * 26 / 100 - cw * 20 / 100});
    int bottom = flowButtons(buttons, listX, listBottom + S(16), listX + listW);
    return bottom + M;
  }

  void paint(HDC dc, const RECT& rc) override {
    drawFrame(dc, listRect_);
    if (facetPage()) drawFrame(dc, facetRect_);
  }

  void onDpiChanged() override {
    setRowHeight(list_);
    if (facetList_) setRowHeight(facetList_);
  }

  // ---- showing and loading -------------------------------------------------------------------

  void onShow() override {
    if (started_) {
      if (!directoryList()) refreshLibraryList();
      return;
    }
    started_ = true;
    switch (kind_) {
      case Kind::Favorites:
      case Kind::Recent: refreshLibraryList(); break;
      case Kind::Popular:
      case Kind::Trending: load(false, false); break;
      case Kind::Near: setupNear(); break;
      case Kind::Hd: setupHd(); break;
      case Kind::Search: setupSearch(); break;
      case Kind::Internet:
      case Kind::Countries:
      case Kind::Genres:
      case Kind::Languages: loadFacets(false); break;
    }
  }

  void onLibraryChanged() override {
    if (!directoryList()) {
      refreshLibraryList();
    } else {
      // names may have changed (a favorite renamed); refresh the visible names and the buttons
      for (size_t i = 0; i < rows_.size(); ++i) {
        std::wstring n = u16(app_.core.library().displayName(rows_[i]));
        wchar_t buf[512] = {0};
        ListView_GetItemText(list_, (int)i, 0, buf, 511);
        if (n != buf) ListView_SetItemText(list_, (int)i, 0, const_cast<wchar_t*>(n.c_str()));
      }
    }
    updateButtons();
  }

  wd::SearchQuery query() const {
    wd::SearchQuery q;
    const auto& set = app_.core.library().settings;
    q.hideBroken = set.hideBroken;
    q.playableOnly = set.playableOnly;
    q.limit = 200;
    switch (kind_) {
      case Kind::Popular: q.order = wd::SearchQuery::Order::Popular; break;
      case Kind::Trending: q.order = wd::SearchQuery::Order::Trending; break;
      case Kind::Near:
        q.countryCode = nearCountry_;
        q.state = selectedState();
        break;
      case Kind::Hd:
        q.hdRadioOnly = true;
        q.state = selectedState();
        if (!q.state.empty()) q.countryCode = "US";
        break;
      case Kind::Search: {
        q.name = wd::trim(u8(windowText(nameEdit_)));
        int c = comboIndex(countryCombo_);
        if (c > 0 && (size_t)(c - 1) < app_.countries.size()) q.countryCode = app_.countries[(size_t)(c - 1)].code;
        if (!q.countryCode.empty()) q.state = selectedState();
        int g = comboIndex(genreCombo_);
        if (g > 0 && (size_t)(g - 1) < app_.tags.size()) q.tag = app_.tags[(size_t)(g - 1)].name;
        int l = comboIndex(langCombo_);
        if (l > 0 && (size_t)(l - 1) < app_.languages.size()) q.language = app_.languages[(size_t)(l - 1)].name;
        q.hdRadioOnly = SendMessageW(hdCheck_, BM_GETCHECK, 0, 0) == BST_CHECKED;
        int s = comboIndex(sortCombo_);
        if (s >= 0 && s < 6) q.order = kSortOrders[s];
        break;
      }
      case Kind::Countries:
        q.countryCode = facetKey_;
        q.state = selectedState();
        break;
      case Kind::Genres: q.tag = facetKey_; break;
      case Kind::Languages: q.language = facetKey_; break;
      case Kind::Internet:
        q.internetOnly = true;
        q.tag = facetKey_ == "*" ? std::string() : facetKey_;
        break;
      default: break;
    }
    return q;
  }

  std::string selectedState() const {
    if (!stateCombo_ || !IsWindowEnabled(stateCombo_)) return std::string();
    int i = comboIndex(stateCombo_);
    if (i <= 0 || (size_t)(i - 1) >= states_.size()) return std::string();
    return states_[(size_t)(i - 1)].name;
  }

  // Loads the list from the directory. append = Show More. userAsked = announce the result.
  void load(bool append, bool userAsked) {
    if (facetPage() && facetKey_.empty()) return;
    wd::SearchQuery q = query();
    if (append) q.offset = nextOffset_;
    int gen = ++gen_;
    loading_ = true;
    error_.clear();
    if (!append) searched_ = true;
    updateSubtitle();
    updateExtraButtons();
    auto out = std::make_shared<std::vector<wd::Station>>();
    auto err = std::make_shared<std::string>();
    auto ok = std::make_shared<bool>(false);
    auto more = std::make_shared<bool>(false);
    wd::Directory* d = &app_.core.directory();
    app_.core.runAsync([d, q, out, err, ok, more] { *ok = d->search(q, *out, *err, more.get()); },
                       [this, gen, q, out, err, ok, more, append, userAsked] {
                         if (gen != gen_) return;
                         loading_ = false;
                         if (!*ok) {
                           error_ = err->empty() ? std::string("The station directory did not answer.") : *err;
                           updateSubtitle();
                           updateExtraButtons();
                           if (userAsked) app_.announce("Could not load the stations. " + error_);
                           return;
                         }
                         nextOffset_ = q.offset + q.limit;
                         mayHaveMore_ = *more;
                         size_t before = append ? rows_.size() : 0;
                         setRows(*out, append);
                         updateSubtitle();
                         updateExtraButtons();
                         if (userAsked) {
                           if (append)
                             app_.announce(wd::format("%d more stations, %d in all.", (int)(rows_.size() - before),
                                                      (int)rows_.size()));
                           else
                             app_.announce(rows_.empty() ? std::string("No stations found.")
                                                         : countText(rows_.size()) + " found.");
                         }
                         if (focusListWhenLoaded_ && !rows_.empty()) {
                           HWND f = GetFocus();
                           if (f == facetList_ || f == filterEdit_) SetFocus(list_);
                         }
                         focusListWhenLoaded_ = false;
                       });
  }

  void setRows(const std::vector<wd::Station>& stations, bool append) {
    std::string selKey;
    int sel = listSelection(list_);
    if (sel >= 0 && (size_t)sel < rows_.size()) selKey = rows_[(size_t)sel].key();
    SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    if (!append) {
      ListView_DeleteAllItems(list_);
      rows_.clear();
    }
    std::set<std::string> seen;
    for (auto& r : rows_) seen.insert(r.key());
    for (auto& s : stations) {
      if (!seen.insert(s.key()).second) continue;
      int row = (int)rows_.size();
      rows_.push_back(s);
      setListRow(list_, row, stationCells(app_, s, nullptr), true);
    }
    SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list_, nullptr, TRUE);
    int want = 0;
    for (size_t i = 0; i < rows_.size(); ++i)
      if (!selKey.empty() && rows_[i].key() == selKey) want = (int)i;
    if (!rows_.empty()) listSelect(list_, want, !append);
    updateButtons();
  }

  void refreshLibraryList() {
    wd::Library& lib = app_.core.library();
    std::vector<wd::Station> st;
    std::vector<std::string> notes;
    if (kind_ == Kind::Favorites) {
      for (auto& f : lib.favorites) {
        st.push_back(f.station);
        notes.push_back(f.note);
      }
    } else {
      st = lib.recents;
    }
    // nothing changed: leave the list alone (no extra speech, selection kept)
    std::wstring sig;
    for (size_t i = 0; i < st.size(); ++i) {
      for (auto& c : stationCells(app_, st[i], kind_ == Kind::Favorites ? &notes[i] : nullptr)) sig += c + L"\x1f";
      sig += L"\x1e";
    }
    if (sig == librarySig_ && ListView_GetItemCount(list_) == (int)st.size()) {
      updateSubtitle();
      updateButtons();
      return;
    }
    librarySig_ = sig;
    std::string selKey;
    int sel = listSelection(list_);
    if (sel >= 0 && (size_t)sel < rows_.size()) selKey = rows_[(size_t)sel].key();
    SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list_);
    rows_ = st;
    notes_ = notes;
    for (size_t i = 0; i < rows_.size(); ++i)
      setListRow(list_, (int)i, stationCells(app_, rows_[i], kind_ == Kind::Favorites ? &notes_[i] : nullptr), true);
    SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list_, nullptr, TRUE);
    int want = std::max(0, std::min(sel, (int)rows_.size() - 1));
    for (size_t i = 0; i < rows_.size(); ++i)
      if (!selKey.empty() && rows_[i].key() == selKey) want = (int)i;
    if (!rows_.empty()) listSelect(list_, want, true);
    updateSubtitle();
    updateButtons();
  }

  // ---- Search, Near Me, HD Radio setup ---------------------------------------------------------

  void setupSearch() {
    app_.withCountries([this] {
      std::vector<std::wstring> items = {L"Any country"};
      for (auto& c : app_.countries) items.push_back(facetText(c));
      fillCombo(countryCombo_, items, 0);
    });
    app_.withTags([this] {
      std::vector<std::wstring> items = {L"Any genre"};
      for (auto& t : app_.tags) items.push_back(facetText(t));
      fillCombo(genreCombo_, items, 0);
    });
    app_.withLanguages([this] {
      std::vector<std::wstring> items = {L"Any language"};
      for (auto& l : app_.languages) items.push_back(facetText(l));
      fillCombo(langCombo_, items, 0);
    });
  }

  void fillStates(const std::string& code, const std::wstring& allText, const std::string& select,
                  std::function<void()> then) {
    states_.clear();
    fillCombo(stateCombo_, {allText}, 0);
    EnableWindow(stateCombo_, FALSE);
    int token = ++statesToken_;
    app_.withStates(code, [this, token, allText, select, then](const std::vector<wd::Facet>& st) {
      if (token != statesToken_) return;
      states_ = st;
      std::vector<std::wstring> items = {allText};
      int sel = 0;
      for (size_t i = 0; i < st.size(); ++i) {
        items.push_back(facetText(st[i]));
        if (!select.empty() && wd::iequals(st[i].name, select)) sel = (int)i + 1;
      }
      fillCombo(stateCombo_, items, sel);
      EnableWindow(stateCombo_, !st.empty());
      if (then) then();
    });
  }

  void setupNear() {
    nearCountry_ = app_.core.homeCountry();
    std::string homeState = app_.core.library().settings.homeState;
    app_.withCountries([this] {
      std::vector<std::wstring> items;
      int sel = -1;
      for (size_t i = 0; i < app_.countries.size(); ++i) {
        items.push_back(facetText(app_.countries[i]));
        if (wd::iequals(app_.countries[i].code, nearCountry_)) sel = (int)i;
      }
      if (items.empty()) return;  // keep the single home-country entry
      if (sel < 0) {
        items.insert(items.begin(), u16(nearCountry_));
        sel = 0;
        nearOffset_ = 1;
      } else {
        nearOffset_ = 0;
      }
      fillCombo(countryCombo_, items, sel);
      updateSubtitle();
    });
    fillStates(nearCountry_, L"Whole country", homeState, [this] { load(false, false); });
  }

  void setupHd() {
    fillStates("US", L"All HD Radio stations", std::string(), nullptr);
    load(false, false);
  }

  // ---- Countries, Genres, Languages ------------------------------------------------------------

  const std::vector<wd::Facet>& allFacets() const {
    if (kind_ == Kind::Internet) return internetFacets_;
    return kind_ == Kind::Countries ? app_.countries : kind_ == Kind::Genres ? app_.tags : app_.languages;
  }
  bool facetsLoaded() const {
    if (kind_ == Kind::Internet) return true;
    return kind_ == Kind::Countries ? app_.countriesLoaded : kind_ == Kind::Genres ? app_.tagsLoaded : app_.languagesLoaded;
  }

  void loadFacets(bool userAsked) {
    if (kind_ == Kind::Internet) {  // the app's own list: no network. All Internet Radio first, then the genres.
      internetFacets_.clear();
      wd::Facet all;
      all.name = "*";
      all.display = "All Internet Radio";
      all.stationCount = (int)wd::catalogInternetCount();
      internetFacets_.push_back(all);
      for (auto& f : wd::catalogInternetGenres()) internetFacets_.push_back(f);
      facetLoading_ = false;
      error_.clear();
      filterFacets();
      if (facetKey_.empty() && !facetShown_.empty()) {
        listSelect(facetList_, 0, false);
        chooseFacet(false);
      }
      updateSubtitle();
      updateExtraButtons();
      return;
    }
    facetLoading_ = true;
    error_.clear();
    updateSubtitle();
    updateExtraButtons();
    auto done = [this, userAsked] {
      facetLoading_ = false;
      if (!facetsLoaded()) {
        error_ = "The station directory did not answer.";
        if (userAsked) app_.announce("Could not load the list. " + error_);
      } else {
        error_.clear();
        filterFacets();
        if (userAsked) app_.announce(wd::format("%d entries.", (int)facetShown_.size()));
      }
      updateSubtitle();
      updateExtraButtons();
    };
    if (kind_ == Kind::Countries) app_.withCountries(done);
    else if (kind_ == Kind::Genres) app_.withTags(done);
    else app_.withLanguages(done);
  }

  void filterFacets() {
    std::string f = wd::toLower(wd::trim(u8(windowText(filterEdit_))));
    std::string selKey = facetKey_;
    facetShown_.clear();
    for (auto& x : allFacets()) {
      std::string text = wd::toLower(x.display.empty() ? x.name : x.display);
      if (f.empty() || text.find(f) != std::string::npos || wd::toLower(x.name).find(f) != std::string::npos)
        facetShown_.push_back(x);
    }
    syncingFacets_ = true;
    SendMessageW(facetList_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(facetList_);
    int sel = -1;
    for (size_t i = 0; i < facetShown_.size(); ++i) {
      setListRow(facetList_, (int)i, {facetText(facetShown_[i]), std::to_wstring(facetShown_[i].stationCount)}, true);
      if (!selKey.empty() && facetKeyOf(facetShown_[i]) == selKey) sel = (int)i;
    }
    SendMessageW(facetList_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(facetList_, nullptr, TRUE);
    if (sel >= 0) listSelect(facetList_, sel, true);
    else if (!facetShown_.empty()) ListView_SetItemState(facetList_, 0, LVIS_FOCUSED, LVIS_FOCUSED);
    syncingFacets_ = false;
  }

  std::string facetKeyOf(const wd::Facet& f) const { return kind_ == Kind::Countries ? f.code : f.name; }

  void chooseFacet(bool userAsked) {
    KillTimer(hwnd_, kFacetTimer);
    int i = listSelection(facetList_);
    if (i < 0 || (size_t)i >= facetShown_.size()) return;
    const wd::Facet& f = facetShown_[(size_t)i];
    std::string key = facetKeyOf(f);
    if (key == facetKey_ && error_.empty() && !rows_.empty() && !userAsked) return;  // already showing it
    facetKey_ = key;
    facetName_ = facetText(f);
    if (kind_ == Kind::Countries) {
      // states first (when the country has them), then the stations
      states_.clear();
      bool wasVisible = stateVisible_;
      stateVisible_ = false;
      if (wasVisible) {
        show(stateLabel_, false);
        show(stateCombo_, false);
        app_.relayout();
      }
      int token = ++statesToken_;
      std::string code = key;
      std::wstring all = L"All of " + facetName_;
      app_.withStates(code, [this, token, all](const std::vector<wd::Facet>& st) {
        if (token != statesToken_) return;
        states_ = st;
        std::vector<std::wstring> items = {all};
        for (auto& s : st) items.push_back(facetText(s));
        fillCombo(stateCombo_, items, 0);
        bool vis = !st.empty();
        if (vis != stateVisible_) {
          stateVisible_ = vis;
          show(stateLabel_, vis);
          show(stateCombo_, vis);
          app_.relayout();
        }
      });
    }
    load(false, userAsked);
  }

  // ---- subtitle and buttons ----------------------------------------------------------------------

  void updateSubtitle() {
    std::string d;
    switch (kind_) {
      case Kind::Favorites: d = "Your favorite stations, in your own order."; break;
      case Kind::Recent: d = "The stations you played most recently, newest first."; break;
      case Kind::Search: d = "Find stations by name, and narrow them down by country, genre and language."; break;
      case Kind::Popular: d = "The stations listened to most, worldwide."; break;
      case Kind::Trending: d = "Stations gaining the most listeners right now."; break;
      case Kind::Near: {
        std::string where = app_.countryName(nearCountry_.empty() ? app_.core.homeCountry() : nearCountry_);
        std::string st = selectedState();
        d = "Stations in " + (st.empty() ? where : st + ", " + where) + ". Set your home in Settings.";
        break;
      }
      case Kind::Hd:
        d = "Stations whose online streams carry an HD Radio channel, such as the extra HD2 and HD3 channels of "
            "US FM stations.";
        break;
      case Kind::Internet:
        d = "Stations made only for the internet: laut.fm, SomaFM and the Icecast directory.";
        if (facetKey_.empty()) d += " Choose a genre, or All Internet Radio.";
        else d += " " + u8(facetName_) + ".";
        break;
      case Kind::Countries:
      case Kind::Genres:
      case Kind::Languages: {
        const char* what = kind_ == Kind::Countries ? "country" : kind_ == Kind::Genres ? "genre" : "language";
        if (facetLoading_) d = "Loading the list...";
        else if (facetKey_.empty()) d = std::string("Choose a ") + what + " to see its stations.";
        else d = u8(facetName_) + ".";
        break;
      }
    }
    std::string s;
    if (!error_.empty()) {
      s = "Could not load the stations. " + error_;
    } else if (loading_) {
      s = "Loading stations...";
    } else if (directoryList()) {
      if (kind_ == Kind::Search && !searched_) s = "Type a station name or choose a filter, then press Search.";
      else if (facetPage() && facetKey_.empty()) s = "";
      else if (facetPage() && facetLoading_) s = "";
      else s = rows_.empty() ? std::string("No stations found.") : countText(rows_.size()) + (mayHaveMore_ ? ", more with Show More." : ".");
    } else if (kind_ == Kind::Favorites) {
      s = rows_.empty() ? "No favorites yet. Add the playing station with Add to Favorites (Ctrl+D), or select a "
                          "station in any list and choose Add to Favorites."
                        : countText(rows_.size()) + ".";
    } else {
      s = rows_.empty() ? std::string("Nothing played yet.") : countText(rows_.size()) + ".";
    }
    std::wstring text = u16(s.empty() ? d : d + " " + s);
    if (setTextIfChanged(subtitle_, text)) app_.relayout();
  }

  void updateExtraButtons() {
    if (!directoryList()) return;
    bool more = mayHaveMore_ && !loading_ && error_.empty() && !rows_.empty();
    bool retry = !error_.empty() && !loading_ && !facetLoading_;
    bool changed = false;
    changed |= setVisible(moreBtn_, more);
    changed |= setVisible(retryBtn_, retry);
    if (changed) app_.relayout();
  }

  bool setVisible(HWND h, bool on) {
    bool visible = (GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0;
    if (visible == on) return false;
    if (!on && GetFocus() == h) SetFocus(list_);
    ShowWindow(h, on ? SW_SHOWNA : SW_HIDE);
    return true;
  }

  void enable(HWND h, bool on) {
    if (!h) return;
    if (!on && GetFocus() == h) SetFocus(list_);
    if ((IsWindowEnabled(h) != FALSE) != on) EnableWindow(h, on);
  }

  void updateButtons() {
    int sel = listSelection(list_);
    bool have = sel >= 0 && (size_t)sel < rows_.size();
    enable(playBtn_, have);
    enable(detailsBtn_, have);
    if (favBtn_) {
      bool fav = have && app_.core.library().isFavorite(rows_[(size_t)sel]);
      if (setTextIfChanged(favBtn_, fav ? L"Remove from Favorites" : L"Add to Favorites")) app_.relayout();
      enable(favBtn_, have);
    }
    enable(upBtn_, have);
    enable(downBtn_, have);
    enable(renameBtn_, have);
    enable(removeBtn_, have);
    enable(clearBtn_, !rows_.empty());
  }

  // ---- actions -----------------------------------------------------------------------------------

  bool selected(wd::Station& out) const {
    int sel = listSelection(list_);
    if (sel < 0 || (size_t)sel >= rows_.size()) return false;
    out = rows_[(size_t)sel];
    return true;
  }

  bool selectedStation(wd::Station& out) const override {
    HWND f = GetFocus();
    bool inList = f == list_ || f == playBtn_ || f == favBtn_ || f == detailsBtn_ || f == upBtn_ || f == downBtn_ ||
                  f == renameBtn_ || f == removeBtn_;
    return inList && f && selected(out);
  }

  void playSelected() {
    wd::Station s;
    if (selected(s)) app_.playStation(s);
  }

  void moveFavorite(int delta) {
    int sel = listSelection(list_);
    wd::Library& lib = app_.core.library();
    int n = (int)lib.favorites.size();
    if (sel < 0 || sel >= n) return;
    int to = sel + delta;
    if (to < 0) {
      app_.announce("Already at the top.");
      return;
    }
    if (to >= n) {
      app_.announce("Already at the bottom.");
      return;
    }
    std::string name = lib.favorites[(size_t)sel].displayName();
    lib.moveFavorite(sel, delta);
    lib.save();
    refreshLibraryList();
    listSelect(list_, to, true);
    updateButtons();
    app_.announce(wd::format("%s moved %s, %d of %d.", name.c_str(), delta < 0 ? "up" : "down", to + 1, n));
  }

  void renameFavorite() {
    int sel = listSelection(list_);
    wd::Library& lib = app_.core.library();
    if (sel < 0 || (size_t)sel >= lib.favorites.size()) return;
    std::wstring out;
    if (!askFavoriteName(app_.main, u16(lib.favorites[(size_t)sel].displayName()), out)) return;
    std::string name = wd::cleanText(u8(out));
    std::string station = lib.favorites[(size_t)sel].station.name;
    lib.renameFavorite(sel, name == station ? std::string() : name);
    lib.save();
    refreshLibraryList();
    app_.announce(name.empty() || name == station ? "Name set back to " + station + "." : "Renamed to " + name + ".");
  }

  void removeSelectedFavorite() {
    wd::Station s;
    if (!selected(s)) return;
    int sel = listSelection(list_);
    app_.core.removeFavorite(s);
    refreshLibraryList();
    if (!rows_.empty()) listSelect(list_, std::min(sel, (int)rows_.size() - 1), true);
    updateButtons();
  }

  void clearHistory() {
    if (MessageBoxW(app_.main, L"Clear the list of recently played stations?", L"Clear History",
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
      return;
    wd::Library& lib = app_.core.library();
    lib.recents.clear();
    lib.touch();
    lib.save();
    refreshLibraryList();
    app_.announce("History cleared.");
  }

  bool onCommand(int id, int code, HWND ctl) override {
    if (!ctl) return false;
    if (code == BN_CLICKED) {
      wd::Station s;
      if (ctl == playBtn_) playSelected();
      else if (ctl == favBtn_) {
        if (selected(s)) app_.toggleFavorite(s);
        updateButtons();
      } else if (ctl == detailsBtn_) {
        if (selected(s)) app_.stationDetails(s);
      } else if (ctl == upBtn_) moveFavorite(-1);
      else if (ctl == downBtn_) moveFavorite(1);
      else if (ctl == renameBtn_) renameFavorite();
      else if (ctl == removeBtn_) removeSelectedFavorite();
      else if (ctl == addAddrBtn_) addStationByAddress(app_, app_.main);
      else if (ctl == clearBtn_) clearHistory();
      else if (ctl == moreBtn_) {
        if (!loading_) load(true, true);
      } else if (ctl == retryBtn_) {
        if (facetPage() && !facetsLoaded()) loadFacets(true);
        else load(false, true);
      } else if (ctl == searchBtn_) {
        KillTimer(hwnd_, kFilterTimer);
        load(false, true);
      } else if (ctl == hdCheck_) {
        filterChanged();
      } else {
        return false;
      }
      return true;
    }
    if (code == CBN_SELCHANGE) {
      if (ctl == countryCombo_) {
        if (kind_ == Kind::Search) {
          int c = comboIndex(countryCombo_);
          std::string code = (c > 0 && (size_t)(c - 1) < app_.countries.size()) ? app_.countries[(size_t)(c - 1)].code : "";
          fillStates(code, L"Any state or region", std::string(), nullptr);
          filterChanged();
        } else if (kind_ == Kind::Near) {
          int c = comboIndex(countryCombo_) - nearOffset_;
          if (c >= 0 && (size_t)c < app_.countries.size()) nearCountry_ = app_.countries[(size_t)c].code;
          fillStates(nearCountry_, L"Whole country", std::string(), nullptr);
          updateSubtitle();
          filterChanged();
        }
        return true;
      }
      if (ctl == stateCombo_ || ctl == genreCombo_ || ctl == langCombo_ || ctl == sortCombo_) {
        if (kind_ == Kind::Near) updateSubtitle();
        filterChanged();
        return true;
      }
    }
    if (code == EN_CHANGE && ctl == filterEdit_) {
      filterFacets();
      return true;
    }
    return false;
  }

  void filterChanged() {
    if (kind_ == Kind::Search && !searched_) return;  // first search waits for the Search button
    SetTimer(hwnd_, kFilterTimer, 700, nullptr);
  }

  void onTimer(UINT_PTR id) override {
    KillTimer(hwnd_, id);
    if (id == kFilterTimer) load(false, false);
    else if (id == kFacetTimer) chooseFacet(false);
  }

  bool onNotify(NMHDR* nm, LRESULT& result) override {
    if (nm->hwndFrom == list_) {
      switch (nm->code) {
        case LVN_ITEMCHANGED: {
          auto* lv = reinterpret_cast<NMLISTVIEW*>(nm);
          if ((lv->uChanged & LVIF_STATE) && ((lv->uNewState ^ lv->uOldState) & LVIS_SELECTED)) updateButtons();
          return true;
        }
        case NM_DBLCLK: {
          auto* ia = reinterpret_cast<NMITEMACTIVATE*>(nm);
          if (ia->iItem >= 0) playSelected();
          return true;
        }
        case NM_RETURN:  // Enter normally arrives as IDOK through IsDialogMessage; this covers the list getting it
          playSelected();
          return true;
        case LVN_KEYDOWN: {
          auto* kd = reinterpret_cast<NMLVKEYDOWN*>(nm);
          if (kd->wVKey == VK_DELETE && kind_ == Kind::Favorites) removeSelectedFavorite();
          return true;
        }
      }
    } else if (facetList_ && nm->hwndFrom == facetList_) {
      if (nm->code == LVN_ITEMCHANGED) {
        auto* lv = reinterpret_cast<NMLISTVIEW*>(nm);
        if (!syncingFacets_ && (lv->uChanged & LVIF_STATE) && (lv->uNewState & LVIS_SELECTED) &&
            !(lv->uOldState & LVIS_SELECTED))
          SetTimer(hwnd_, kFacetTimer, 450, nullptr);
        return true;
      }
      if (nm->code == NM_DBLCLK || nm->code == NM_RETURN) {
        focusListWhenLoaded_ = true;
        chooseFacet(true);
        return true;
      }
    }
    return false;
  }

  void onEnter(HWND focus) override {
    if (focus == list_) {
      playSelected();
    } else if (focus == nameEdit_) {
      KillTimer(hwnd_, kFilterTimer);
      load(false, true);
    } else if (focus == facetList_) {
      focusListWhenLoaded_ = true;
      chooseFacet(true);
    } else if (focus == filterEdit_) {
      if (!facetShown_.empty()) {
        SetFocus(facetList_);
        if (listSelection(facetList_) < 0) listSelect(facetList_, 0, true);
      }
    }
  }

  void onContextMenu(HWND from, int x, int y) override {
    if (from != list_) return;
    int sel = listSelection(list_);
    if (sel < 0 || (size_t)sel >= rows_.size()) return;
    if (x == -1 && y == -1) {
      RECT r;
      ListView_GetItemRect(list_, sel, &r, LVIR_LABEL);
      POINT p = {r.left + S(12), r.bottom};
      ClientToScreen(list_, &p);
      x = p.x;
      y = p.y;
    }
    wd::Station s = rows_[(size_t)sel];
    app_.showStationMenu(hwnd_, x, y, s);
    updateButtons();
  }

 private:
  Kind kind_;
  HWND title_ = nullptr, subtitle_ = nullptr, list_ = nullptr;
  HWND nameLabel_ = nullptr, nameEdit_ = nullptr, searchBtn_ = nullptr;
  HWND countryLabel_ = nullptr, countryCombo_ = nullptr, stateLabel_ = nullptr, stateCombo_ = nullptr;
  HWND genreLabel_ = nullptr, genreCombo_ = nullptr, langLabel_ = nullptr, langCombo_ = nullptr;
  HWND sortLabel_ = nullptr, sortCombo_ = nullptr, hdCheck_ = nullptr;
  HWND filterLabel_ = nullptr, filterEdit_ = nullptr, facetList_ = nullptr;
  HWND playBtn_ = nullptr, favBtn_ = nullptr, detailsBtn_ = nullptr, upBtn_ = nullptr, downBtn_ = nullptr,
       renameBtn_ = nullptr, removeBtn_ = nullptr, clearBtn_ = nullptr, moreBtn_ = nullptr, retryBtn_ = nullptr,
       addAddrBtn_ = nullptr;
  RECT listRect_{}, facetRect_{};
  std::vector<wd::Station> rows_;
  std::vector<std::string> notes_;
  std::wstring librarySig_;
  std::vector<wd::Facet> states_, facetShown_, internetFacets_;
  std::string facetKey_, nearCountry_;
  std::wstring facetName_;
  int nearOffset_ = 0;
  int gen_ = 0, statesToken_ = 0, nextOffset_ = 0;
  bool started_ = false, loading_ = false, facetLoading_ = false, mayHaveMore_ = false, searched_ = false;
  bool stateVisible_ = false, syncingFacets_ = false, focusListWhenLoaded_ = false;
  std::string error_;
};

std::unique_ptr<Page> makeStationListPage(App& app, const std::string& id) {
  return std::unique_ptr<Page>(new StationListPage(app, id));
}

}  // namespace wdw
