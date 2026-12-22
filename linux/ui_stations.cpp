// Berry Burst Radio for Linux — station list pages: Favorites, Recently Played, Search, Popular Worldwide,
// Trending Now, Near Me, HD Radio, Internet Radio, Countries, Genres and Languages.
#include <algorithm>
#include <set>

#include "catalog.h"
#include "ui.h"

namespace wdl {
namespace {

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

const char* kSortNames[] = {"Most popular", "Trending", "Most votes", "Name", "Recently updated", "Best quality"};
const wd::SearchQuery::Order kSortOrders[] = {wd::SearchQuery::Order::Popular, wd::SearchQuery::Order::Trending,
                                              wd::SearchQuery::Order::Votes,   wd::SearchQuery::Order::Name,
                                              wd::SearchQuery::Order::RecentlyChanged, wd::SearchQuery::Order::Bitrate};

}  // namespace

class StationListPage : public Page {
 public:
  StationListPage(App& a, const std::string& id) : Page(a, id), kind_(kindFor(id)) {}
  ~StationListPage() override {
    if (filterTimer_) g_source_remove(filterTimer_);
    if (facetTimer_) g_source_remove(facetTimer_);
  }

  bool scrolls() const override { return false; }
  bool directoryList() const { return kind_ != Kind::Favorites && kind_ != Kind::Recent; }
  bool facetPage() const {
    return kind_ == Kind::Countries || kind_ == Kind::Genres || kind_ == Kind::Languages || kind_ == Kind::Internet;
  }

  // ---- building ----------------------------------------------------------------------------------

  void build() override {
    subtitle_ = addTitle(pageTitle(id_), "");

    if (kind_ == Kind::Search) {
      nameEdit_ = makeEntry("Station name", "For example: jazz, BBC, KEXP");
      g_signal_connect(nameEdit_, "activate", G_CALLBACK(+[](GtkEntry*, gpointer self) {
                         auto* p = static_cast<StationListPage*>(self);
                         p->cancelFilterTimer();
                         p->load(false, true);
                       }),
                       this);
      GtkWidget* row = labelled("Station _name", nameEdit_);
      searchBtn_ = makeButton("Search", [this] {
        cancelFilterTimer();
        load(false, true);
      });
      gtk_box_pack_start(GTK_BOX(row), searchBtn_, FALSE, FALSE, 0);
      add(row);

      countryCombo_ = makeCombo("Country", [this](int c) {
        std::string code = (c > 0 && (size_t)(c - 1) < app_.countries.size()) ? app_.countries[(size_t)(c - 1)].code : "";
        fillStates(code, "Any state or region", std::string(), nullptr);
        filterChanged();
      });
      stateCombo_ = makeCombo("State or region", [this](int) { filterChanged(); });
      genreCombo_ = makeCombo("Genre", [this](int) { filterChanged(); });
      langCombo_ = makeCombo("Language", [this](int) { filterChanged(); });
      sortCombo_ = makeCombo("Sort by", [this](int) { filterChanged(); });
      hdCheck_ = makeCheck("Only HD Radio stations", false, [this](bool) { filterChanged(); });
      fillComboSilently(countryCombo_, {"Any country"}, 0);
      fillComboSilently(stateCombo_, {"Any state or region"}, 0);
      gtk_widget_set_sensitive(stateCombo_, FALSE);
      fillComboSilently(genreCombo_, {"Any genre"}, 0);
      fillComboSilently(langCombo_, {"Any language"}, 0);
      fillComboSilently(sortCombo_, std::vector<std::string>(std::begin(kSortNames), std::end(kSortNames)), 0);

      GtkWidget* grid = gtk_grid_new();
      gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
      gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
      int r = 0;
      auto gridRow = [&](const char* label, GtkWidget* ctl, int col) {
        GtkWidget* l = gtk_label_new_with_mnemonic(label);
        gtk_label_set_xalign(GTK_LABEL(l), 0.0f);
        gtk_label_set_mnemonic_widget(GTK_LABEL(l), ctl);
        gtk_grid_attach(GTK_GRID(grid), l, col * 2, r, 1, 1);
        gtk_grid_attach(GTK_GRID(grid), ctl, col * 2 + 1, r, 1, 1);
        gtk_widget_set_margin_start(l, col ? 24 : 0);
      };
      gridRow("_Country", countryCombo_, 0);
      gridRow("S_tate or region", stateCombo_, 1);
      ++r;
      gridRow("_Genre", genreCombo_, 0);
      gridRow("_Language", langCombo_, 1);
      ++r;
      gridRow("S_ort by", sortCombo_, 0);
      gtk_widget_set_margin_start(hdCheck_, 24);
      gtk_grid_attach(GTK_GRID(grid), hdCheck_, 2, r, 2, 1);
      gtk_widget_show_all(grid);
      add(grid);
    } else if (kind_ == Kind::Near) {
      countryCombo_ = makeCombo("Country", [this](int i) {
        int c = i - nearOffset_;
        if (c >= 0 && (size_t)c < app_.countries.size()) nearCountry_ = app_.countries[(size_t)c].code;
        fillStates(nearCountry_, "Whole country", std::string(), nullptr);
        updateSubtitle();
        filterChanged();
      });
      stateCombo_ = makeCombo("State or region", [this](int) {
        updateSubtitle();
        filterChanged();
      });
      fillComboSilently(countryCombo_, {app_.countryName(app_.core.homeCountry())}, 0);
      fillComboSilently(stateCombo_, {"Whole country"}, 0);
      gtk_widget_set_sensitive(stateCombo_, FALSE);
      GtkWidget* row = hbox(24);
      gtk_box_pack_start(GTK_BOX(row), labelled("_Country", countryCombo_), FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(row), labelled("S_tate or region", stateCombo_), FALSE, FALSE, 0);
      add(row);
    } else if (kind_ == Kind::Hd) {
      stateCombo_ = makeCombo("State", [this](int) { filterChanged(); });
      fillComboSilently(stateCombo_, {"All HD Radio stations"}, 0);
      add(labelled("S_tate (United States)", stateCombo_));
    }

    std::string listName;
    switch (kind_) {
      case Kind::Favorites: listName = "Favorite stations"; break;
      case Kind::Recent: listName = "Recently played stations"; break;
      case Kind::Search: listName = "Search results"; break;
      default: listName = pageTitle(id_) + " stations"; break;
    }
    list_.reset(new ListView(listName, {"Name", "Location", "Genre", kind_ == Kind::Favorites ? "Note" : "Quality"}, true));
    list_->setMinHeight(240);
    list_->onSelect = [this](int) { updateButtons(); };
    list_->onActivate = [this](int) { playSelected(); };
    list_->onKey = [this](guint key, GdkModifierType mods) {
      if (kind_ == Kind::Favorites && mods == 0 && (key == GDK_KEY_Delete || key == GDK_KEY_KP_Delete)) {
        removeSelectedFavorite();
        return true;
      }
      return false;
    };
    list_->onContextMenu = [this](int row, GdkEvent* ev) {
      if (row < 0 || (size_t)row >= rows_.size()) return;
      wd::Station s = rows_[(size_t)row];
      app_.showStationMenu(s, ev, list_->view());
      updateButtons();
    };

    // buttons
    buttons_ = vbox(8);
    GtkWidget* row1 = hbox(8);
    gtk_box_pack_start(GTK_BOX(buttons_), row1, FALSE, FALSE, 0);
    auto addBtn = [](GtkWidget* row, GtkWidget* b) { gtk_box_pack_start(GTK_BOX(row), b, FALSE, FALSE, 0); };
    playBtn_ = makeButton("Play", [this] { playSelected(); });
    addBtn(row1, playBtn_);
    if (kind_ != Kind::Favorites) {
      favBtn_ = makeButton("Add to Favorites", [this] {
        wd::Station s;
        if (selected(s)) app_.toggleFavorite(s);
        updateButtons();
      });
      addBtn(row1, favBtn_);
    }
    detailsBtn_ = makeButton("Details...", [this] {
      wd::Station s;
      if (selected(s)) app_.stationDetails(s);
    });
    addBtn(row1, detailsBtn_);
    if (kind_ == Kind::Favorites) {
      upBtn_ = makeButton("Move Up", [this] { moveFavorite(-1); });
      downBtn_ = makeButton("Move Down", [this] { moveFavorite(1); });
      addBtn(row1, upBtn_);
      addBtn(row1, downBtn_);
      GtkWidget* row2 = hbox(8);
      gtk_box_pack_start(GTK_BOX(buttons_), row2, FALSE, FALSE, 0);
      renameBtn_ = makeButton("Rename...", [this] { renameFavorite(); });
      removeBtn_ = makeButton("Remove", [this] { removeSelectedFavorite(); });
      addAddrBtn_ = makeButton("Add Station by Address...", [this] { addStationByAddress(app_); });
      addBtn(row2, renameBtn_);
      addBtn(row2, removeBtn_);
      addBtn(row2, addAddrBtn_);
    }
    if (kind_ == Kind::Recent) {
      clearBtn_ = makeButton("Clear History", [this] { clearHistory(); });
      addBtn(row1, clearBtn_);
    }
    if (directoryList()) {
      moreBtn_ = makeButton("Show More", [this] {
        if (!loading_) load(true, true);
      });
      retryBtn_ = makeButton("Try Again", [this] {
        if (facetPage() && !facetsLoaded()) loadFacets(true);
        else load(false, true);
      });
      addBtn(row1, moreBtn_);
      addBtn(row1, retryBtn_);
      gtk_widget_hide(moreBtn_);
      gtk_widget_hide(retryBtn_);
    }

    if (facetPage()) {
      const char* what = kind_ == Kind::Countries ? "Countries" : kind_ == Kind::Languages ? "Languages" : "Genres";
      GtkWidget* cols = hbox(24);
      GtkWidget* left = vbox(12);
      gtk_widget_set_size_request(left, 260, -1);
      filterEdit_ = makeEntry(std::string("Filter ") + what, "Type to filter");
      gtk_entry_set_width_chars(GTK_ENTRY(filterEdit_), 16);
      g_signal_connect(filterEdit_, "changed", G_CALLBACK(+[](GtkEditable*, gpointer self) {
                         static_cast<StationListPage*>(self)->filterFacets();
                       }),
                       this);
      g_signal_connect(filterEdit_, "activate", G_CALLBACK(+[](GtkEntry*, gpointer self) {
                         auto* p = static_cast<StationListPage*>(self);
                         if (p->facetShown_.empty()) return;
                         gtk_widget_grab_focus(p->facetList_->view());
                         if (p->facetList_->selected() < 0) p->facetList_->select(0);
                       }),
                       this);
      GtkWidget* frow = labelled("_Filter", filterEdit_);
      gtk_box_pack_start(GTK_BOX(left), frow, FALSE, FALSE, 0);
      // the filter's spoken name says what it filters
      setAccName(filterEdit_, std::string("Filter ") + what);
      facetList_.reset(new ListView(kind_ == Kind::Internet ? std::string("Internet Radio genres") : std::string(what),
                                    {kind_ == Kind::Countries ? "Country" : kind_ == Kind::Languages ? "Language" : "Genre",
                                     "Stations"},
                                    true));
      facetList_->onSelect = [this](int) {
        if (facetTimer_) g_source_remove(facetTimer_);
        facetTimer_ = g_timeout_add(450, +[](gpointer self) -> gboolean {
          auto* p = static_cast<StationListPage*>(self);
          p->facetTimer_ = 0;
          p->chooseFacet(false);
          return G_SOURCE_REMOVE;
        }, this);
      };
      facetList_->onActivate = [this](int) {
        focusListWhenLoaded_ = true;
        chooseFacet(true);
      };
      gtk_box_pack_start(GTK_BOX(left), facetList_->widget(), TRUE, TRUE, 0);
      gtk_box_pack_start(GTK_BOX(cols), left, FALSE, FALSE, 0);

      GtkWidget* right = vbox(12);
      if (kind_ == Kind::Countries) {
        stateCombo_ = makeCombo("State or region", [this](int) { filterChanged(); });
        stateRow_ = labelled("S_tate or region", stateCombo_);
        gtk_box_pack_start(GTK_BOX(right), stateRow_, FALSE, FALSE, 0);
        gtk_widget_hide(stateRow_);
      }
      gtk_box_pack_start(GTK_BOX(right), list_->widget(), TRUE, TRUE, 0);
      gtk_box_pack_start(GTK_BOX(right), buttons_, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(cols), right, TRUE, TRUE, 0);
      add(cols, true);
    } else {
      add(list_->widget(), true);
      add(buttons_);
    }
    updateSubtitle();
    updateButtons();
  }

  GtkWidget* firstFocus() override {
    if (kind_ == Kind::Search) return nameEdit_;
    if (facetPage()) return facetList_->view();
    return list_ ? list_->view() : nullptr;
  }

  // ---- showing and loading -----------------------------------------------------------------------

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
      // names may have changed (a favorite renamed): refresh the rows
      for (size_t i = 0; i < rows_.size(); ++i) list_->setRow((int)i, stationCells(app_, rows_[i], nullptr));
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
        q.name = wd::trim(entryText(nameEdit_));
        int c = comboIndex(countryCombo_);
        if (c > 0 && (size_t)(c - 1) < app_.countries.size()) q.countryCode = app_.countries[(size_t)(c - 1)].code;
        if (!q.countryCode.empty()) q.state = selectedState();
        int g = comboIndex(genreCombo_);
        if (g > 0 && (size_t)(g - 1) < app_.tags.size()) q.tag = app_.tags[(size_t)(g - 1)].name;
        int l = comboIndex(langCombo_);
        if (l > 0 && (size_t)(l - 1) < app_.languages.size()) q.language = app_.languages[(size_t)(l - 1)].name;
        q.hdRadioOnly = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(hdCheck_)) != FALSE;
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
    if (!stateCombo_ || !gtk_widget_is_sensitive(stateCombo_)) return std::string();
    if (stateRow_ && !gtk_widget_get_visible(stateRow_)) return std::string();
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
                           if ((facetList_ && app_.focusIsIn(facetList_->view())) || (filterEdit_ && app_.focusIsIn(filterEdit_)))
                             gtk_widget_grab_focus(list_->view());
                         }
                         focusListWhenLoaded_ = false;
                       });
  }

  void setRows(const std::vector<wd::Station>& stations, bool append) {
    std::string selKey;
    int sel = list_->selected();
    if (sel >= 0 && (size_t)sel < rows_.size()) selKey = rows_[(size_t)sel].key();
    if (!append) rows_.clear();
    std::set<std::string> seen;
    for (auto& r : rows_) seen.insert(r.key());
    std::vector<std::vector<std::string>> cells;
    for (auto& s : stations) {
      if (!seen.insert(s.key()).second) continue;
      rows_.push_back(s);
      cells.push_back(stationCells(app_, s, nullptr));
    }
    if (append)
      list_->appendRows(cells);
    else
      list_->setRows(cells);
    int want = 0;
    for (size_t i = 0; i < rows_.size(); ++i)
      if (!selKey.empty() && rows_[i].key() == selKey) want = (int)i;
    if (!rows_.empty()) list_->select(want, !append);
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
    std::vector<std::vector<std::string>> cells;
    std::string sig;
    for (size_t i = 0; i < st.size(); ++i) {
      cells.push_back(stationCells(app_, st[i], kind_ == Kind::Favorites ? &notes[i] : nullptr));
      for (auto& c : cells.back()) sig += c + "\x1f";
      sig += "\x1e";
    }
    // nothing changed: leave the list alone (no extra speech, selection kept)
    if (sig == librarySig_ && list_->count() == (int)st.size()) {
      updateSubtitle();
      updateButtons();
      return;
    }
    librarySig_ = sig;
    std::string selKey;
    int sel = list_->selected();
    if (sel >= 0 && (size_t)sel < rows_.size()) selKey = rows_[(size_t)sel].key();
    rows_ = st;
    notes_ = notes;
    list_->setRows(cells);
    int want = std::max(0, std::min(sel, (int)rows_.size() - 1));
    for (size_t i = 0; i < rows_.size(); ++i)
      if (!selKey.empty() && rows_[i].key() == selKey) want = (int)i;
    if (!rows_.empty()) list_->select(want, true);
    updateSubtitle();
    updateButtons();
  }

  // ---- Search, Near Me, HD Radio setup -----------------------------------------------------------

  void setupSearch() {
    app_.withCountries([this] {
      std::vector<std::string> items = {"Any country"};
      for (auto& c : app_.countries) items.push_back(facetText(c));
      fillComboSilently(countryCombo_, items, 0);
    });
    app_.withTags([this] {
      std::vector<std::string> items = {"Any genre"};
      for (auto& t : app_.tags) items.push_back(facetText(t));
      fillComboSilently(genreCombo_, items, 0);
    });
    app_.withLanguages([this] {
      std::vector<std::string> items = {"Any language"};
      for (auto& l : app_.languages) items.push_back(facetText(l));
      fillComboSilently(langCombo_, items, 0);
    });
  }

  void fillStates(const std::string& code, const std::string& allText, const std::string& select,
                  std::function<void()> then) {
    states_.clear();
    fillComboSilently(stateCombo_, {allText}, 0);
    gtk_widget_set_sensitive(stateCombo_, FALSE);
    int token = ++statesToken_;
    app_.withStates(code, [this, token, allText, select, then](const std::vector<wd::Facet>& st) {
      if (token != statesToken_) return;
      states_ = st;
      std::vector<std::string> items = {allText};
      int sel = 0;
      for (size_t i = 0; i < st.size(); ++i) {
        items.push_back(facetText(st[i]));
        if (!select.empty() && wd::iequals(st[i].name, select)) sel = (int)i + 1;
      }
      fillComboSilently(stateCombo_, items, sel);
      gtk_widget_set_sensitive(stateCombo_, !st.empty());
      if (then) then();
    });
  }

  void setupNear() {
    nearCountry_ = app_.core.homeCountry();
    std::string homeState = app_.core.library().settings.homeState;
    app_.withCountries([this] {
      std::vector<std::string> items;
      int sel = -1;
      for (size_t i = 0; i < app_.countries.size(); ++i) {
        items.push_back(facetText(app_.countries[i]));
        if (wd::iequals(app_.countries[i].code, nearCountry_)) sel = (int)i;
      }
      if (items.empty()) return;  // keep the single home-country entry
      if (sel < 0) {
        items.insert(items.begin(), nearCountry_);
        sel = 0;
        nearOffset_ = 1;
      } else {
        nearOffset_ = 0;
      }
      fillComboSilently(countryCombo_, items, sel);
      updateSubtitle();
    });
    fillStates(nearCountry_, "Whole country", homeState, [this] { load(false, false); });
  }

  void setupHd() {
    fillStates("US", "All HD Radio stations", std::string(), nullptr);
    load(false, false);
  }

  // ---- Countries, Genres, Languages, Internet Radio ----------------------------------------------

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
        facetList_->select(0, false);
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
    if (!facetList_) return;
    std::string f = wd::toLower(wd::trim(entryText(filterEdit_)));
    std::string selKey = facetKey_;
    facetShown_.clear();
    for (auto& x : allFacets()) {
      std::string text = wd::toLower(facetText(x));
      if (f.empty() || text.find(f) != std::string::npos || wd::toLower(x.name).find(f) != std::string::npos)
        facetShown_.push_back(x);
    }
    std::vector<std::vector<std::string>> cells;
    int sel = -1;
    for (size_t i = 0; i < facetShown_.size(); ++i) {
      cells.push_back({facetText(facetShown_[i]), std::to_string(facetShown_[i].stationCount)});
      if (!selKey.empty() && facetKeyOf(facetShown_[i]) == selKey) sel = (int)i;
    }
    facetList_->setRows(cells, sel);
  }

  std::string facetKeyOf(const wd::Facet& f) const { return kind_ == Kind::Countries ? f.code : f.name; }

  void chooseFacet(bool userAsked) {
    if (facetTimer_) {
      g_source_remove(facetTimer_);
      facetTimer_ = 0;
    }
    int i = facetList_->selected();
    if (i < 0 || (size_t)i >= facetShown_.size()) return;
    const wd::Facet& f = facetShown_[(size_t)i];
    std::string key = facetKeyOf(f);
    if (key == facetKey_ && error_.empty() && !rows_.empty() && !userAsked) return;  // already showing it
    facetKey_ = key;
    facetName_ = facetText(f);
    if (kind_ == Kind::Countries) {
      // states first (when the country has them), then the stations
      states_.clear();
      showWidget(stateRow_, false);
      int token = ++statesToken_;
      std::string all = "All of " + facetName_;
      app_.withStates(key, [this, token, all](const std::vector<wd::Facet>& st) {
        if (token != statesToken_) return;
        states_ = st;
        std::vector<std::string> items = {all};
        for (auto& s : st) items.push_back(facetText(s));
        fillComboSilently(stateCombo_, items, 0);
        gtk_widget_set_sensitive(stateCombo_, TRUE);
        showWidget(stateRow_, !st.empty());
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
        else d += " " + facetName_ + ".";
        break;
      case Kind::Countries:
      case Kind::Genres:
      case Kind::Languages: {
        const char* what = kind_ == Kind::Countries ? "country" : kind_ == Kind::Genres ? "genre" : "language";
        if (facetLoading_) d = "Loading the list...";
        else if (facetKey_.empty()) d = std::string("Choose a ") + what + " to see its stations.";
        else d = facetName_ + ".";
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
      else if (facetPage() && (facetKey_.empty() || facetLoading_)) s = "";
      else s = rows_.empty() ? std::string("No stations found.") : countText(rows_.size()) + (mayHaveMore_ ? ", more with Show More." : ".");
    } else if (kind_ == Kind::Favorites) {
      s = rows_.empty() ? "No favorites yet. Add the playing station with Add to Favorites (Ctrl+D), or select a "
                          "station in any list and choose Add to Favorites."
                        : countText(rows_.size()) + ".";
    } else {
      s = rows_.empty() ? std::string("Nothing played yet.") : countText(rows_.size()) + ".";
    }
    setLabelText(subtitle_, s.empty() ? d : d + " " + s);
  }

  void updateExtraButtons() {
    if (!directoryList()) return;
    bool more = mayHaveMore_ && !loading_ && error_.empty() && !rows_.empty();
    bool retry = !error_.empty() && !loading_ && !facetLoading_;
    setVisible(moreBtn_, more);
    setVisible(retryBtn_, retry);
  }

  void setVisible(GtkWidget* w, bool on) {
    if (!w || (gtk_widget_get_visible(w) != FALSE) == on) return;
    if (!on && app_.focusIsIn(w)) gtk_widget_grab_focus(list_->view());
    showWidget(w, on);
  }

  void enable(GtkWidget* w, bool on) {
    if (!w) return;
    if (!on && app_.focusIsIn(w)) gtk_widget_grab_focus(list_->view());
    if ((gtk_widget_get_sensitive(w) != FALSE) != on) gtk_widget_set_sensitive(w, on);
  }

  void updateButtons() {
    if (!list_) return;
    int sel = list_->selected();
    bool have = sel >= 0 && (size_t)sel < rows_.size();
    enable(playBtn_, have);
    enable(detailsBtn_, have);
    if (favBtn_) {
      bool fav = have && app_.core.library().isFavorite(rows_[(size_t)sel]);
      setButtonTitle(favBtn_, fav ? "Remove from Favorites" : "Add to Favorites");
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
    int sel = list_ ? list_->selected() : -1;
    if (sel < 0 || (size_t)sel >= rows_.size()) return false;
    out = rows_[(size_t)sel];
    return true;
  }

  bool selectedStation(wd::Station& out) const override {
    if (!list_) return false;
    bool inList = app_.focusIsIn(list_->view()) || app_.focusIsIn(buttons_);
    return inList && selected(out);
  }

  void playSelected() {
    wd::Station s;
    if (selected(s)) app_.playStation(s);
  }

  void moveFavorite(int delta) {
    int sel = list_->selected();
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
    list_->select(to, true);
    updateButtons();
    app_.announce(wd::format("%s moved %s, %d of %d.", name.c_str(), delta < 0 ? "up" : "down", to + 1, n));
  }

  void renameFavorite() {
    int sel = list_->selected();
    wd::Library& lib = app_.core.library();
    if (sel < 0 || (size_t)sel >= lib.favorites.size()) return;
    std::string out;
    if (!askFavoriteName(app_, lib.favorites[(size_t)sel].displayName(), out)) return;
    std::string name = wd::cleanText(out);
    std::string station = lib.favorites[(size_t)sel].station.name;
    lib.renameFavorite(sel, name == station ? std::string() : name);
    lib.save();
    refreshLibraryList();
    app_.announce(name.empty() || name == station ? "Name set back to " + station + "." : "Renamed to " + name + ".");
  }

  void removeSelectedFavorite() {
    wd::Station s;
    if (!selected(s)) return;
    int sel = list_->selected();
    app_.core.removeFavorite(s);
    refreshLibraryList();
    if (!rows_.empty()) list_->select(std::min(sel, (int)rows_.size() - 1), true);
    updateButtons();
  }

  void clearHistory() {
    GtkWidget* d = gtk_message_dialog_new(GTK_WINDOW(app_.window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                          GTK_BUTTONS_YES_NO, "Clear the list of recently played stations?");
    gtk_window_set_title(GTK_WINDOW(d), "Clear History");
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_NO);
    int r = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    if (r != GTK_RESPONSE_YES) return;
    wd::Library& lib = app_.core.library();
    lib.recents.clear();
    lib.touch();
    lib.save();
    refreshLibraryList();
    app_.announce("History cleared.");
  }

  void cancelFilterTimer() {
    if (filterTimer_) g_source_remove(filterTimer_);
    filterTimer_ = 0;
  }

  void filterChanged() {
    if (kind_ == Kind::Search && !searched_) return;  // the first search waits for the Search button
    cancelFilterTimer();
    filterTimer_ = g_timeout_add(700, +[](gpointer self) -> gboolean {
      auto* p = static_cast<StationListPage*>(self);
      p->filterTimer_ = 0;
      p->load(false, false);
      return G_SOURCE_REMOVE;
    }, this);
  }

 private:
  Kind kind_;
  GtkWidget* subtitle_ = nullptr;
  std::unique_ptr<ListView> list_, facetList_;
  GtkWidget* nameEdit_ = nullptr;
  GtkWidget* searchBtn_ = nullptr;
  GtkWidget* countryCombo_ = nullptr;
  GtkWidget* stateCombo_ = nullptr;
  GtkWidget* stateRow_ = nullptr;
  GtkWidget* genreCombo_ = nullptr;
  GtkWidget* langCombo_ = nullptr;
  GtkWidget* sortCombo_ = nullptr;
  GtkWidget* hdCheck_ = nullptr;
  GtkWidget* filterEdit_ = nullptr;
  GtkWidget* buttons_ = nullptr;
  GtkWidget *playBtn_ = nullptr, *favBtn_ = nullptr, *detailsBtn_ = nullptr, *upBtn_ = nullptr, *downBtn_ = nullptr,
            *renameBtn_ = nullptr, *removeBtn_ = nullptr, *clearBtn_ = nullptr, *moreBtn_ = nullptr,
            *retryBtn_ = nullptr, *addAddrBtn_ = nullptr;
  std::vector<wd::Station> rows_;
  std::vector<std::string> notes_;
  std::string librarySig_;
  std::vector<wd::Facet> states_, facetShown_, internetFacets_;
  std::string facetKey_, nearCountry_, facetName_;
  int nearOffset_ = 0;
  int gen_ = 0, statesToken_ = 0, nextOffset_ = 0;
  bool started_ = false, loading_ = false, facetLoading_ = false, mayHaveMore_ = false, searched_ = false;
  bool focusListWhenLoaded_ = false;
  guint filterTimer_ = 0, facetTimer_ = 0;
  std::string error_;
};

std::unique_ptr<Page> makeStationListPage(App& app, const std::string& id) {
  return std::unique_ptr<Page>(new StationListPage(app, id));
}

}  // namespace wdl
