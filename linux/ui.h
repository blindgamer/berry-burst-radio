// Berry Burst Radio for Linux — the GTK 3 user interface: main window, sidebar, pages, player bar.
//
// Accessibility first, as on the Mac and Windows: only standard GTK widgets (no custom drawing of controls), so
// Linda, Orca and every other AT-SPI screen reader reads them. Every control has a name: a visible label tied to
// it (gtk_label_set_mnemonic_widget, which also sets ATK's labelled-by relation) and the ATK name set as well.
// Announcements go out as ATK "notification" signals on the window (AT-SPI object:announcement), which Linda and
// Orca speak, and, when Settings asks, also through Speech Dispatcher. The theme is the desktop's own (high
// contrast and large text themes included): the app's CSS sets only sizes and spacing, never colours.
#pragma once
#include <gtk/gtk.h>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app_core.h"

namespace wdl {

class App;

// ---------------------------------------------------------------------------------------------------------
// Widget helpers (ui_widgets.cpp). Every maker returns a widget that is already shown (gtk_widget_show), named
// for screen readers and a Tab stop. "Silent" setters change what a control shows without calling its handler,
// so code that mirrors the core's state never acts as if the user had chosen something.

void setAccName(GtkWidget* w, const std::string& name);
void setAccDescription(GtkWidget* w, const std::string& text);
// Text styles (CSS classes): "wd-title" page title, "wd-station" station name on Now Playing, "wd-section"
// section heading, "wd-bold"; secondary text uses GTK's own "dim-label".
GtkWidget* makeLabel(const std::string& text, const char* cssClass = nullptr, bool wrap = true);
void setLabelText(GtkWidget* label, const std::string& text);  // only when it changed (no needless events)
// A heading screen readers know as one (ATK role heading), e.g. a page title or a section.
GtkWidget* makeHeading(const std::string& text, const char* cssClass, int level);
GtkWidget* makeButton(const std::string& title, std::function<void()> onClick);
void setButtonTitle(GtkWidget* button, const std::string& title);  // its spoken name follows
GtkWidget* makeCheck(const std::string& title, bool on, std::function<void(bool)> onToggle);
void setCheckSilently(GtkWidget* check, bool on);
// A standard GtkComboBoxText. Up, Down, Home, End, Page Up and Page Down choose at once while it is closed;
// Space or Alt+Down opens it. onChange gets the index chosen by the user.
GtkWidget* makeCombo(const std::string& accName, std::function<void(int)> onChange);
void fillComboSilently(GtkWidget* combo, const std::vector<std::string>& items, int sel);
void setComboSilently(GtkWidget* combo, int index);
int comboIndex(GtkWidget* combo);
// A horizontal GtkScale (slider) with its value spoken as text by screen readers. onChange gets the new value.
GtkWidget* makeSlider(const std::string& accName, double lo, double hi, double step, std::function<void(double)> onChange);
void setSliderSilently(GtkWidget* slider, double value);
double sliderValue(GtkWidget* slider);
GtkWidget* makeEntry(const std::string& accName, const std::string& placeholder = std::string());
std::string entryText(GtkWidget* entry);
// A visible label before a control (or above it when !sideBySide), tied to it: Alt+the underlined letter
// reaches it when the text has a mnemonic ("_Country"), and screen readers read the label as its name.
GtkWidget* labelled(const std::string& labelText, GtkWidget* control, bool sideBySide = true);
GtkWidget* hbox(int spacing = 12);
GtkWidget* vbox(int spacing = 12);
// A read-only text area screen readers can read line by line (Station Details, Help).
GtkWidget* makeReadOnlyText(const std::string& accName, const std::string& text, int minHeight);
void showWidget(GtkWidget* w, bool on);  // hiding a focused widget first moves the focus on, never to nowhere

// ---------------------------------------------------------------------------------------------------------
// A list: a GtkTreeView of text columns in a scrolled window, the standard list screen readers read row by row
// (each column header is spoken as the column's name). One column without headers makes a plain list (the
// Type of radio, Brand and Model lists, the Countries / Genres / Languages lists, the sidebar).
class ListView {
 public:
  ListView(const std::string& accName, const std::vector<std::string>& columns, bool headers);
  ~ListView();
  GtkWidget* widget() const { return scroller_; }  // pack this
  GtkWidget* view() const { return view_; }        // the focus target
  void setRows(const std::vector<std::vector<std::string>>& rows, int select = -1);  // silent
  void setRow(int index, const std::vector<std::string>& cells);                     // silent
  void appendRows(const std::vector<std::vector<std::string>>& rows);               // silent
  int count() const;
  int selected() const;                        // -1 when none
  void select(int index, bool scroll = true);  // silent (onSelect is not called)
  void setMinHeight(int px);
  std::function<void(int)> onSelect;    // the user moved the selection to a row
  std::function<void(int)> onActivate;  // Return, Enter or a double click on a row
  std::function<bool(guint keyval, GdkModifierType mods)> onKey;  // true when handled (Delete, ...)
  // The context menu: a right click, the Menu key or Shift+F10 on a row. ev is null from the keyboard.
  std::function<void(int, GdkEvent* ev)> onContextMenu;

 private:
  static void selChanged(GtkTreeSelection* sel, gpointer self);
  static void rowActivated(GtkTreeView*, GtkTreePath* path, GtkTreeViewColumn*, gpointer self);
  static gboolean keyPress(GtkWidget*, GdkEventKey* ev, gpointer self);
  static gboolean buttonPress(GtkWidget*, GdkEventButton* ev, gpointer self);
  static gboolean popupMenu(GtkWidget*, gpointer self);
  GtkWidget* scroller_ = nullptr;
  GtkWidget* view_ = nullptr;
  GtkListStore* store_ = nullptr;
  int columns_ = 1;
  int silent_ = 0;
};

// ---------------------------------------------------------------------------------------------------------
// One page (or the player bar). build() fills box_, a vertical box with 24 px margins and 12 px spacing.
// Pages whose content is a form (Now Playing, Radio Sound, Settings) scroll as a whole (scrolls() true); station
// list pages fill the window and let their lists scroll (scrolls() false).
class Page {
 public:
  Page(App& app, const std::string& id) : app_(app), id_(id) {}
  virtual ~Page() {}
  GtkWidget* widget();  // made on first use: build() runs then
  bool built() const { return root_ != nullptr; }
  virtual bool scrolls() const { return true; }
  virtual void build() = 0;
  virtual GtkWidget* firstFocus() { return nullptr; }  // where the focus goes when the page is opened
  virtual void onShow() {}
  virtual void onHide() {}
  virtual void onTick(const wd::PlayerStatus& st) {}  // about 4 times a second while shown
  virtual void onLibraryChanged() {}                  // favorites or recents changed
  virtual void onSoundChanged() {}                    // radio, adjustments, volume or mute changed anywhere
  virtual void onLogoChanged() {}                     // App::logo changed
  // The station selected in the page's list, when the focus is in that list (Station menu, Ctrl+D).
  virtual bool selectedStation(wd::Station& out) const { return false; }
  const std::string& id() const { return id_; }
  GtkWidget* box() const { return box_; }

 protected:
  // The page's title (a heading) and its subtitle line (returned, for status text).
  GtkWidget* addTitle(const std::string& title, const std::string& subtitle);
  void add(GtkWidget* w, bool expand = false);  // packs w into box_
  App& app_;
  std::string id_;
  GtkWidget* root_ = nullptr;  // what the window shows
  GtkWidget* box_ = nullptr;
};

// ---------------------------------------------------------------------------------------------------------
// The Type of radio, Brand and Model lists (Now Playing and Radio Sound): three plain lists side by side, never
// combo boxes (the user's rule, from testing on Windows: screen readers read lists reliably). Arrowing through a
// list switches the sound at once; a type or a brand goes to the model last used there (else its first); once
// arrowing pauses, it announces which radio plays ("Radio: GE 7-4612A (1990s).").
class RadioChooser {
 public:
  explicit RadioChooser(App& app);
  ~RadioChooser();
  GtkWidget* widget() const { return box_; }  // the three lists, each under its label
  GtkWidget* firstList() const;
  void sync();  // show the core's current radio

 private:
  void fillBrands(const std::string& type);
  void fillModels(const std::string& type, const std::string& brand);
  void chosen(int which, int row);
  void scheduleAnnouncement();
  static gboolean announceLater(gpointer self);
  App& app_;
  GtkWidget* box_ = nullptr;
  std::unique_ptr<ListView> type_, brand_, model_;
  std::vector<std::string> types_;   // category id of each Type of radio row
  std::vector<std::string> brands_;  // brand of each Brand row
  std::vector<size_t> models_;       // radioProfiles() index of each Model row
  std::string brandsType_, modelsKey_;
  guint timer_ = 0;
};
std::string radioAnnouncement(const std::string& profileId);  // "Radio: GE 7-4612A (1990s)."

std::unique_ptr<Page> makeNowPlayingPage(App& app);
std::unique_ptr<Page> makePlayerBar(App& app);
std::unique_ptr<Page> makeStationListPage(App& app, const std::string& id);
std::unique_ptr<Page> makeSoundPage(App& app);
std::unique_ptr<Page> makeSettingsPage(App& app);

// Dialogs (ui_dialogs.cpp): modal GTK dialogs with standard buttons; Escape closes them.
void showStationDetails(App& app, const wd::Station& st);
bool askFavoriteName(App& app, const std::string& current, std::string& out);
// Add Station by Address: checks the stream, then adds it to Favorites (stays open while checking or when the
// stream can't be reached; pressing Add Station again with the same address adds it anyway).
void addStationByAddress(App& app);
void showHelp(App& app, const std::string& text);
void showAbout(App& app);
bool chooseFolder(App& app, const std::string& title, const std::string& current, std::string& out);

// Shared text for station lists (ui_widgets.cpp)
std::vector<std::string> stationCells(App& app, const wd::Station& s, const std::string* note);
std::string facetText(const wd::Facet& f);

// ---------------------------------------------------------------------------------------------------------
class App {
 public:
  App();
  ~App();
  int run(int argc, char** argv);

  wd::AppCore core;
  GtkWidget* window = nullptr;

  // ---- pages ----
  void showPage(int index, bool focusPage);
  void showPageById(const std::string& id, bool focusPage);
  int pageIndex(const std::string& id) const;
  Page* currentPage() const;
  Page* page(int index) const { return index >= 0 && index < (int)pages_.size() ? pages_[(size_t)index].get() : nullptr; }
  bool focusIsIn(GtkWidget* container) const;  // the window's focus widget is container or inside it

  // ---- accessibility ----
  void announce(const std::string& text);  // through the screen reader (and Speech Dispatcher when asked)

  // ---- station actions ----
  void playStation(const wd::Station& s);
  void toggleFavorite(const wd::Station& s);
  void stationDetails(const wd::Station& s);
  void copyStreamAddress(const wd::Station& s);
  void openWebsite(const wd::Station& s);
  void openUri(const std::string& uri);
  bool targetStation(wd::Station& out);  // selected station when the focus is in a list, else the current one
  void showStationMenu(const wd::Station& s, GdkEvent* ev, GtkWidget* anchor);  // ev null: from the keyboard

  // ---- shared directory data (loaded once, in the background) ----
  void withCountries(std::function<void()> then);
  void withTags(std::function<void()> then);
  void withLanguages(std::function<void()> then);
  void withStates(const std::string& countryCode, std::function<void(const std::vector<wd::Facet>&)> then);
  std::vector<wd::Facet> countries, tags, languages;
  bool countriesLoaded = false, tagsLoaded = false, languagesLoaded = false;
  std::string countryName(const std::string& code) const;

  // ---- station logo for Now Playing (96 px, rounded corners), null when there is none ----
  GdkPixbuf* logo = nullptr;

  // Any thread: run fn on the UI thread.
  void post(std::function<void()> fn);

 private:
  void buildWindow();
  void buildMenus(GtkWidget* menubar, GtkAccelGroup* accel);
  void buildSidebar();
  void onTick();
  void onMenu(const std::string& cmd);
  void cyclePane(int dir);
  void focusPage(Page* p);
  void requestLogo(const wd::Station& s);
  void loadFacets(int which);  // 0 countries, 1 tags, 2 languages
  void saveWindowFrame();
  void restoreWindowFrame();
  void updateMenus();
  void speakAloud(const std::string& text);
  static gboolean tickCb(gpointer self);
  static gboolean keyPressCb(GtkWidget*, GdkEventKey* ev, gpointer self);
  static gboolean deleteCb(GtkWidget*, GdkEvent*, gpointer self);
  static gboolean runQueuedCb(gpointer self);

  std::vector<std::unique_ptr<Page>> pages_;
  std::unique_ptr<Page> bar_;
  int current_ = -1;
  GtkWidget* sidebar_ = nullptr;   // GtkTreeView "Sections"
  GtkTreeStore* sideStore_ = nullptr;
  std::vector<std::string> sidePaths_;  // tree path of each page's row
  GtkWidget* host_ = nullptr;      // holds the current page
  GtkWidget* barHost_ = nullptr;
  bool syncingSidebar_ = false;
  std::map<std::string, GtkWidget*> menuItems_;  // command -> menu item (titles that change)
  GtkWidget* soundMenuItem_ = nullptr;
  uint64_t libVersion_ = 0;
  std::string soundKey_, logoKey_;
  int logoGen_ = 0;
  guint tickTimer_ = 0;
  bool closing_ = false;
  std::mutex qm_;
  std::deque<std::function<void()>> queue_;
  std::vector<std::function<void()>> waiting_[3];
  bool loading_[3] = {false, false, false};
  std::map<std::string, std::vector<wd::Facet>> states_;
  void* speech_ = nullptr;  // SPDConnection*, opened on first use
};

extern App* g_app;

}  // namespace wdl
