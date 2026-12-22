// Berry Burst Radio for Windows — the Win32 user interface: main window, sidebar, pages, player bar.
#pragma once
#include "win_common.h"

#include <commctrl.h>

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app_core.h"

struct IAccPropServices;
struct IRawElementProviderSimple;

namespace wdw {

constexpr UINT WM_APP_RUN = WM_APP + 1;  // run queued UI functions (the core's poster)

enum : int {
  IDM_EXIT = 40001,
  IDM_PLAYPAUSE,
  IDM_STOP,
  IDM_PREV,
  IDM_NEXT,
  IDM_VOLUP,
  IDM_VOLDOWN,
  IDM_MUTE,
  IDM_WHATS,
  IDM_FAVORITE,
  IDM_DETAILS,
  IDM_COPYURL,
  IDM_WEBSITE,
  IDM_ORIGINAL,
  IDM_RESETSOUND,
  IDM_HELP,
  IDM_ABOUT,
  IDM_NEXTPANE,
  IDM_PREVPANE,
  IDM_RECORD,
  IDM_OPENRECFOLDER,
  IDM_ADDADDRESS,
  IDM_PAGE_BASE = 41000,     // + page index
  IDM_CTX_PLAY = 43001,
  IDM_CTX_FAV,
  IDM_CTX_DETAILS,
  IDM_CTX_COPY,
  IDM_CTX_WEB,
  IDM_PROFILE_BASE = 50000,  // + profile index (room for kProfileMenuMax radios; menu ids stop at 65535)
};
constexpr int kProfileMenuMax = 15000;

// Font roles (stored on each control so a DPI change can re-apply the right font).
enum FontRole { FR_BODY = 1, FR_SMALL, FR_BOLD, FR_SECTION, FR_TITLE, FR_STATION, FR_NAV };

struct Theme {
  bool dark = false, highContrast = false;
  COLORREF window = 0, sidebar = 0, card = 0, input = 0, text = 0, secondary = 0, accent = 0, border = 0;
  COLORREF selBack = 0, selText = 0;
  HBRUSH brWindow = nullptr, brSidebar = nullptr, brCard = nullptr, brInput = nullptr;
  void build(int mode);  // settings.theme: 0 follow Windows, 1 light, 2 dark
  void release();
};

struct Fonts {
  HFONT body = nullptr, small = nullptr, bold = nullptr, section = nullptr, title = nullptr, station = nullptr,
        nav = nullptr;
  std::wstring face;
  void build(int dpi);
  void release();
  HFONT get(int role) const;
};

class App;

// One page (or the player bar): a container window holding native controls.
class Page {
 public:
  Page(App& app, const std::string& id) : app_(app), id_(id) {}
  virtual ~Page() {}
  HWND create(HWND parent);
  virtual void build() = 0;                       // create the controls
  virtual int layout(int width, int height) = 0;  // place them; returns the content height
  virtual HWND firstFocus() { return nullptr; }
  virtual void onShow() {}
  virtual void onHide() {}
  virtual bool onCommand(int id, int code, HWND ctl) { return false; }
  virtual bool onNotify(NMHDR* nm, LRESULT& result) { return false; }
  virtual void onHScroll(HWND ctl, int code) {}
  virtual void onTick(const wd::PlayerStatus& st) {}
  virtual void onLibraryChanged() {}
  virtual void onSoundChanged() {}               // profile / adjustments / volume changed somewhere
  virtual void paint(HDC dc, const RECT& rc) {}  // custom painting over the page background
  virtual bool selectedStation(wd::Station& out) const { return false; }  // focused list's selection
  virtual void onContextMenu(HWND from, int x, int y) {}
  virtual void onTimer(UINT_PTR id) {}
  virtual void onEnter(HWND focus) {}  // Return pressed where no control takes it
  virtual void onDpiChanged() {}
  virtual COLORREF background() const;  // page background colour
  bool onCard(HWND ctl) const;
  bool isSecondary(HWND ctl) const;
  const std::string& id() const { return id_; }
  HWND hwnd() const { return hwnd_; }

 protected:
  HWND addStatic(const std::wstring& text, int fontRole = FR_BODY, DWORD extra = 0);
  HWND addButton(const std::wstring& text, bool primary = false);
  HWND addCheck(const std::wstring& text);
  HWND addEdit(const std::wstring& accName, const std::wstring& cue = std::wstring());
  // Always a standard Windows combo box: NVDA, JAWS, Narrator and the rest read those everywhere. Never owner-drawn.
  HWND addCombo(const std::wstring& accName);
  HWND addTrackbar(const std::wstring& accName, int lo, int hi);
  HWND addList(const std::wstring& accName, const std::vector<std::wstring>& columns, bool headers = true);
  void setRowHeight(HWND list);
  int S(int v) const;
  void place(HWND h, int x, int y, int w, int hgt);
  void show(HWND h, bool on);  // hiding a focused control first moves focus to the next control
  int flowButtons(const std::vector<HWND>& buttons, int x, int y, int right);  // returns the bottom
  void markCard(HWND h) { card_.push_back(h); }
  void markSecondary(HWND h) { secondary_.push_back(h); }
  int nextId_ = 100;
  App& app_;
  std::string id_;
  HWND hwnd_ = nullptr;
  std::vector<HWND> card_, secondary_;
};

// The Type of radio, Brand and Model lists (Now Playing and the Radio Sound page). Standard list views, as in the
// first release, never combo boxes: NVDA, JAWS and Narrator read each row as you arrow, and choosing a row switches
// the sound at once. A type or a brand goes to the model last used there (else its first model), and once arrowing
// pauses it says which radio plays. The page creates the three lists (addList) and passes them in.
// (December 2026: as combo boxes, owner-drawn and then standard, testers' screen readers did not read them.)
class RadioChooser {
 public:
  explicit RadioChooser(App& app) : app_(app) {}
  void attach(HWND page, HWND type, HWND brand, HWND model, UINT_PTR announceTimer);
  bool owns(HWND ctl) const { return ctl && (ctl == type_ || ctl == brand_ || ctl == model_); }
  bool onNotify(NMHDR* nm);  // true when a row was chosen in one of the three lists (the sound changed)
  bool onTimer(UINT_PTR id);  // true when it was the announcement timer
  void sync();                // show the core's current radio
  void sizeColumns();         // after the page placed the lists: each list's one column fills it

 private:
  void fillBrands(const std::string& type);
  void fillModels(const std::string& type, const std::string& brand);
  void selectRow(HWND list, int row);
  App& app_;
  HWND page_ = nullptr, type_ = nullptr, brand_ = nullptr, model_ = nullptr;
  UINT_PTR timer_ = 0;
  std::string brandsType_, modelsKey_;  // what the Brand and Model lists show
  std::vector<int> types_;              // the category of each Type of radio row
  std::vector<std::string> brands_;     // the brand of each Brand row
  std::vector<size_t> models_;          // the radioProfiles() index of each Model row
  bool syncing_ = false;                // rows chosen by sync() itself are not acted on
};
std::string radioAnnouncement(const std::string& profileId);  // "Radio: GE 7-4612A (1990s)."

std::unique_ptr<Page> makeNowPlayingPage(App& app);
std::unique_ptr<Page> makePlayerBar(App& app);
std::unique_ptr<Page> makeStationListPage(App& app, const std::string& id);
std::unique_ptr<Page> makeSoundPage(App& app);
std::unique_ptr<Page> makeSettingsPage(App& app);

// Dialogs (ui_dialogs.cpp)
void showStationDetails(App& app, const wd::Station& st);
bool askFavoriteName(HWND owner, const std::wstring& current, std::wstring& out);
// Add Station by Address: checks the stream, then adds it to Favorites (stays open while checking or when the
// stream can't be reached; pressing Add Station again with the same address adds it anyway).
void addStationByAddress(App& app, HWND owner);
void showHelp(HWND owner, const std::string& text);

// Shared helpers (ui_page.cpp)
std::wstring windowText(HWND h);
bool setTextIfChanged(HWND h, const std::wstring& text);  // true when it changed
std::wstring escapeAmp(const std::wstring& s);            // "&" -> "&&" for button titles
std::wstring withCrLf(const std::string& utf8);           // "\n" -> "\r\n" for edit controls
int measureTextHeight(HWND ctl, int width);               // wrapped height of the control's text
int measureTextWidth(HWND ctl);                           // single line
int buttonWidth(HWND btn, int minWidth);
void fillCombo(HWND combo, const std::vector<std::wstring>& items, int sel);
int comboIndex(HWND combo);
int listSelection(HWND list);
void listSelect(HWND list, int row, bool ensureVisible = true);
void setListColumns(HWND list, const std::vector<int>& widths);
void setListRow(HWND list, int row, const std::vector<std::wstring>& cells, bool insert);
std::vector<std::wstring> stationCells(App& app, const wd::Station& s, const std::string* note);
void drawCard(HDC dc, const RECT& r);
void drawFrame(HDC dc, const RECT& r);  // thin border around a list
void drawLogo(HDC dc, const RECT& box);  // the station logo, or a radio drawing when there is none
std::wstring facetText(const wd::Facet& f);

class App {
 public:
  App();
  ~App();
  bool init(HINSTANCE inst, int showCmd);
  int run();

  wd::AppCore core;
  HINSTANCE inst = nullptr;
  HWND main = nullptr;
  Theme theme;
  Fonts fonts;
  int dpi = 96;
  int S(int v) const { return MulDiv(v, dpi, 96); }

  // ---- pages ----
  void showPage(int index, bool focusPage);
  void showPageById(const std::string& id, bool focusPage);
  int pageIndex(const std::string& id) const;
  Page* currentPage() const;
  Page* page(int index) const { return index >= 0 && index < (int)pages_.size() ? pages_[(size_t)index].get() : nullptr; }
  void relayout();  // a page's content changed size
  void scrollIntoView(HWND ctl);
  void applyTheme();  // after the theme setting or the Windows theme changed

  // ---- accessibility ----
  void announce(const std::string& text);
  void setAccName(HWND h, const std::wstring& name);
  void setFontRole(HWND h, int role);
  void applyThemeTo(HWND root);  // colours + dark mode for every control under root

  // ---- station actions ----
  void playStation(const wd::Station& s);
  void toggleFavorite(const wd::Station& s);
  void stationDetails(const wd::Station& s);
  void copyStreamAddress(const wd::Station& s);
  void openWebsite(const wd::Station& s);
  bool targetStation(wd::Station& out);  // selected station when focus is in a list, else the current one
  void showStationMenu(HWND owner, int x, int y, const wd::Station& s);

  // ---- shared directory data (loaded once, in the background) ----
  void withCountries(std::function<void()> then);
  void withTags(std::function<void()> then);
  void withLanguages(std::function<void()> then);
  void withStates(const std::string& countryCode, std::function<void(const std::vector<wd::Facet>&)> then);
  std::vector<wd::Facet> countries, tags, languages;
  bool countriesLoaded = false, tagsLoaded = false, languagesLoaded = false;
  std::string countryName(const std::string& code) const;

  // ---- station logo for Now Playing ----
  HBITMAP logo = nullptr;
  int logoW = 0, logoH = 0;

  LRESULT ctlColor(Page* p, UINT msg, HDC dc, HWND ctl);
  LRESULT customDrawCheck(Page* p, NMCUSTOMDRAW* cd);
  static LRESULT CALLBACK PanelProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

 private:
  static LRESULT CALLBACK MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
  static LRESULT CALLBACK HostProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
  LRESULT mainProc(UINT msg, WPARAM wp, LPARAM lp);
  LRESULT hostProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);
  void createChildren();
  void buildMenu();
  void buildAccelerators();
  void layout();
  void layoutPage();
  void setScroll(int y);
  void onMenu(int id);
  void onInitMenu(HMENU m);
  void onTick();
  void onActivateFocus();
  void cyclePane(int dir);
  void onDpiChanged(int newDpi, const RECT* suggested);
  void saveWindowFrame();
  void placeWindow(bool haveSaved, const RECT& saved, bool maxed, int showCmd);
  void requestLogo(const wd::Station& s);
  void runQueued();
  void post(std::function<void()> fn);
  void syncTree(int index);
  void loadAnnouncers();
  void loadFacets(int which);  // 0 countries, 1 tags, 2 languages

  std::vector<std::unique_ptr<Page>> pages_;
  std::unique_ptr<Page> bar_;
  int current_ = -1;
  HWND tree_ = nullptr, host_ = nullptr;
  std::vector<HTREEITEM> treeItems_;  // per page
  std::vector<HTREEITEM> groupItems_;
  bool syncingTree_ = false;
  HACCEL accel_ = nullptr;
  HMENU stationMenu_ = nullptr, soundMenu_ = nullptr;
  int scrollY_ = 0, contentH_ = 0;
  bool scrollShown_ = false, inLayout_ = false;
  HWND lastFocus_ = nullptr;
  uint64_t libVersion_ = 0;
  std::string soundKey_;
  std::string logoKey_;
  int logoGen_ = 0;
  std::mutex qm_;
  std::deque<std::function<void()>> queue_;
  bool closing_ = false, restoring_ = false;
  std::atomic<HWND> postTarget_{nullptr};  // the window, once it exists (post() runs on any thread)
  IAccPropServices* accProps_ = nullptr;
  bool accPropsTried_ = false;
  // announcements
  HMODULE uiaLib_ = nullptr, nvdaLib_ = nullptr;
  HRESULT(WINAPI* uiaHost_)(HWND, IRawElementProviderSimple**) = nullptr;
  HRESULT(WINAPI* uiaRaise_)(IRawElementProviderSimple*, int, int, BSTR, BSTR) = nullptr;
  unsigned long(__stdcall* nvdaTest_)() = nullptr;
  unsigned long(__stdcall* nvdaSpeak_)(const wchar_t*) = nullptr;
  LRESULT(WINAPI* uiaReturn_)(HWND, WPARAM, LPARAM, IRawElementProviderSimple*) = nullptr;
  IRawElementProviderSimple* uiaProvider_ = nullptr;
  std::vector<std::function<void()>> waiting_[3];
  bool loading_[3] = {false, false, false};
  std::map<std::string, std::vector<wd::Facet>> states_;
};

extern App* g_app;

}  // namespace wdw
