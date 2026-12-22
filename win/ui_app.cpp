// Berry Burst Radio for Windows — main window: sidebar, page host (scrolls when a page is taller than the
// window), player bar, menus, keys, announcements, theme, DPI, station actions.
#include "ui.h"
#include "catalog.h"

#include <dwmapi.h>
#include <oleacc.h>
#include <shellapi.h>
#include <uiautomation.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <wincodec.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "platform.h"

namespace wdw {

App* g_app = nullptr;

namespace {
const GUID kClsidAccPropServices = {0xb5f8350b, 0x0548, 0x48b1, {0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7}};
const GUID kIidAccPropServices = {0x6e26e776, 0x04f0, 0x495d, {0x80, 0xe4, 0x33, 0x30, 0x35, 0x2e, 0x31, 0x69}};
const GUID kPropIdAccName = {0x608d3df8, 0x8128, 0x4aa7, {0xa4, 0x28, 0xf5, 0x5e, 0x49, 0x26, 0x72, 0x91}};
const UINT_PTR kTickTimer = 1;
const wchar_t* kFontProp = L"WorldDialFont";
}  // namespace

static bool parseFrame(const std::string& f, RECT& rc, bool& maxed);

namespace {

bool systemUsesDarkApps() {
  DWORD value = 1, size = sizeof value;
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                   L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
    return false;
  return value == 0;
}

bool highContrastOn() {
  HIGHCONTRASTW hc{};
  hc.cbSize = sizeof hc;
  return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

int windowDpi(HWND h) {
  using Fn = UINT(WINAPI*)(HWND);
  static Fn fn = procAddress<Fn>(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
  if (fn && h) {
    UINT d = fn(h);
    if (d) return (int)d;
  }
  HDC dc = GetDC(nullptr);
  int d = GetDeviceCaps(dc, LOGPIXELSY);
  ReleaseDC(nullptr, dc);
  return d > 0 ? d : 96;
}
}  // namespace

// ---------------------------------------------------------------------------------------------
// Theme and fonts

void Theme::build(int mode) {
  release();
  highContrast = highContrastOn();
  dark = !highContrast && (mode == 2 || (mode == 0 && systemUsesDarkApps()));
  if (highContrast) {
    window = sidebar = card = input = GetSysColor(COLOR_WINDOW);
    text = secondary = GetSysColor(COLOR_WINDOWTEXT);
    accent = GetSysColor(COLOR_HIGHLIGHT);
    border = GetSysColor(COLOR_WINDOWTEXT);
    selBack = GetSysColor(COLOR_HIGHLIGHT);
    selText = GetSysColor(COLOR_HIGHLIGHTTEXT);
  } else if (dark) {
    window = RGB(0x1C, 0x1D, 0x21);
    sidebar = RGB(0x16, 0x17, 0x1A);
    card = RGB(0x25, 0x27, 0x2C);
    input = RGB(0x2B, 0x2D, 0x33);
    text = RGB(0xEC, 0xED, 0xEF);
    secondary = RGB(0xA3, 0xA9, 0xB5);
    accent = RGB(0x6E, 0xA8, 0xFE);
    border = RGB(0x3A, 0x3D, 0x45);
    selBack = RGB(0x2E, 0x4A, 0x7A);
    selText = RGB(0xFF, 0xFF, 0xFF);
  } else {
    window = RGB(0xF6, 0xF7, 0xFB);
    sidebar = RGB(0xEC, 0xEF, 0xF5);
    card = RGB(0xFF, 0xFF, 0xFF);
    input = RGB(0xFF, 0xFF, 0xFF);
    text = RGB(0x1B, 0x1D, 0x22);
    secondary = RGB(0x5B, 0x62, 0x70);
    accent = RGB(0x2F, 0x6F, 0xED);
    border = RGB(0xD5, 0xDA, 0xE3);
    selBack = RGB(0x2F, 0x6F, 0xED);
    selText = RGB(0xFF, 0xFF, 0xFF);
  }
  brWindow = CreateSolidBrush(window);
  brSidebar = CreateSolidBrush(sidebar);
  brCard = CreateSolidBrush(card);
  brInput = CreateSolidBrush(input);
}

void Theme::release() {
  for (HBRUSH* b : {&brWindow, &brSidebar, &brCard, &brInput})
    if (*b) {
      DeleteObject(*b);
      *b = nullptr;
    }
}

static bool fontInstalled(const wchar_t* name) {
  LOGFONTW lf{};
  lf.lfCharSet = DEFAULT_CHARSET;
  lstrcpynW(lf.lfFaceName, name, LF_FACESIZE);
  bool found = false;
  HDC dc = GetDC(nullptr);
  EnumFontFamiliesExW(
      dc, &lf,
      [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) -> int {
        *reinterpret_cast<bool*>(lp) = true;
        return 0;
      },
      reinterpret_cast<LPARAM>(&found), 0);
  ReleaseDC(nullptr, dc);
  return found;
}

void Fonts::build(int dpi) {
  release();
  static const bool variable = fontInstalled(L"Segoe UI Variable Text");  // Windows 11
  face = variable ? L"Segoe UI Variable Text" : L"Segoe UI";
  auto make = [&](int tenthsPt, int weight) {
    return CreateFontW(-MulDiv(tenthsPt, dpi, 720), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                       face.c_str());
  };
  body = make(100, FW_NORMAL);
  small = make(90, FW_NORMAL);
  bold = make(100, FW_SEMIBOLD);
  section = make(115, FW_SEMIBOLD);
  title = make(165, FW_SEMIBOLD);
  station = make(200, FW_SEMIBOLD);
  nav = make(105, FW_NORMAL);
}

void Fonts::release() {
  for (HFONT* f : {&body, &small, &bold, &section, &title, &station, &nav})
    if (*f) {
      DeleteObject(*f);
      *f = nullptr;
    }
}

HFONT Fonts::get(int role) const {
  switch (role) {
    case FR_SMALL: return small;
    case FR_BOLD: return bold;
    case FR_SECTION: return section;
    case FR_TITLE: return title;
    case FR_STATION: return station;
    case FR_NAV: return nav;
    default: return body;
  }
}

// ---------------------------------------------------------------------------------------------
// App

App::App() { g_app = this; }

App::~App() {
  core.shutdown();  // already done on a normal close; if the window never opened, stop the workers before
                    // the queue they post to (declared after core) is destroyed
  if (accProps_) accProps_->Release();
  if (logo) DeleteObject(logo);
  theme.release();
  fonts.release();
  if (accel_) DestroyAcceleratorTable(accel_);
  g_app = nullptr;
}

bool App::init(HINSTANCE instance, int showCmd) {
  inst = instance;
  INITCOMMONCONTROLSEX icc{sizeof icc, ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES |
                                           ICC_BAR_CLASSES | ICC_WIN95_CLASSES};
  InitCommonControlsEx(&icc);

  HICON icon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
  if (!icon) icon = LoadIconW(nullptr, IDI_APPLICATION);
  HICON smallIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                      GetSystemMetrics(SM_CYSMICON), LR_SHARED);
  WNDCLASSEXW wc{};
  wc.cbSize = sizeof wc;
  wc.lpfnWndProc = MainProc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = icon;
  wc.hIconSm = smallIcon ? smallIcon : icon;
  wc.lpszClassName = L"WorldDialMain";
  if (!RegisterClassExW(&wc)) return false;
  WNDCLASSEXW pc{};
  pc.cbSize = sizeof pc;
  pc.style = CS_DBLCLKS;
  pc.lpfnWndProc = PanelProc;
  pc.hInstance = inst;
  pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  pc.lpszClassName = L"WorldDialPanel";
  if (!RegisterClassExW(&pc)) return false;
  WNDCLASSEXW hc{};
  hc.cbSize = sizeof hc;
  hc.lpfnWndProc = HostProc;
  hc.hInstance = inst;
  hc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  hc.lpszClassName = L"WorldDialHost";
  if (!RegisterClassExW(&hc)) return false;

  // The library first: it holds the theme and the window position. Work the core finishes before the
  // window exists waits in the queue (see post()).
  std::string err;
  core.start([this](std::function<void()> f) { post(std::move(f)); }, err);

  // Create the window where it was last time, so it starts on the right monitor (and DPI).
  RECT saved{};
  bool maxed = false;
  bool haveSaved = parseFrame(core.library().settings.windowFrame, saved, maxed);
  main = CreateWindowExW(0, L"WorldDialMain", u16(wd::kAppName).c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                         haveSaved ? (int)saved.left : CW_USEDEFAULT, haveSaved ? (int)saved.top : CW_USEDEFAULT,
                         haveSaved ? (int)(saved.right - saved.left) : CW_USEDEFAULT,
                         haveSaved ? (int)(saved.bottom - saved.top) : CW_USEDEFAULT, nullptr, nullptr, inst, this);
  if (!main) return false;
  postTarget_.store(main);
  dpi = windowDpi(main);

  theme.build(core.library().settings.theme);
  fonts.build(dpi);
  BOOL darkBar = theme.dark ? TRUE : FALSE;
  if (FAILED(DwmSetWindowAttribute(main, 20, &darkBar, sizeof darkBar)))
    DwmSetWindowAttribute(main, 19, &darkBar, sizeof darkBar);

  loadAnnouncers();
  createChildren();
  buildMenu();
  buildAccelerators();
  applyThemeTo(main);
  showPageById("now", false);
  placeWindow(haveSaved, saved, maxed, showCmd);
  Page* p = currentPage();
  HWND f = p ? p->firstFocus() : nullptr;
  if (!f || !IsWindowVisible(f)) f = tree_;
  SetFocus(f);
  lastFocus_ = f;
  libVersion_ = core.library().version();
  SetTimer(main, kTickTimer, 250, nullptr);
  if (!err.empty()) {
    wd::logf("Windows: %s", err.c_str());
    std::wstring msg = u16(err) + L".\n\nCheck that speakers or headphones are connected and turned on in "
                                  L"Windows sound settings, then restart " + u16(wd::kAppName) + L".";
    post([this, msg] { MessageBoxW(main, msg.c_str(), u16(wd::kAppName).c_str(), MB_OK | MB_ICONWARNING); });
  }
  PostMessageW(main, WM_APP_RUN, 0, 0);  // run anything queued while the window was being made
  return true;
}

int App::run() {
  MSG msg;
  HWND restore = nullptr;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    if (accel_ && main && TranslateAcceleratorW(main, accel_, &msg)) continue;
    if (!(main && IsDialogMessageW(main, &msg))) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    HWND f = GetFocus();
    if (f && f != restore && main && IsChild(main, f)) {
      restore = f;
      lastFocus_ = f;
      scrollIntoView(f);
    }
  }
  return (int)msg.wParam;
}

// Any thread: queue fn to run on the window thread.
void App::post(std::function<void()> fn) {
  {
    std::lock_guard<std::mutex> lk(qm_);
    queue_.push_back(std::move(fn));
  }
  HWND target = postTarget_.load();
  if (target) PostMessageW(target, WM_APP_RUN, 0, 0);
}

void App::runQueued() {
  std::deque<std::function<void()>> q;
  {
    std::lock_guard<std::mutex> lk(qm_);
    q.swap(queue_);
  }
  if (closing_) return;
  for (auto& f : q)
    if (f) f();
}

// ---- children -----------------------------------------------------------------------------------

void App::createChildren() {
  tree_ = CreateWindowExW(0, WC_TREEVIEWW, L"",
                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT |
                              TVS_DISABLEDRAGDROP | TVS_NOHSCROLL | TVS_NONEVENHEIGHT,
                          0, 0, 10, 10, main, (HMENU)(INT_PTR)10, inst, nullptr);
  TreeView_SetExtendedStyle(tree_, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
  setFontRole(tree_, FR_NAV);
  setAccName(tree_, L"Sections");
  TreeView_SetItemHeight(tree_, S(32));
  TreeView_SetIndent(tree_, S(14));

  host_ = CreateWindowExW(WS_EX_CONTROLPARENT, L"WorldDialHost", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 10,
                          10, main, nullptr, inst, this);

  const auto& ps = wd::pages();
  std::vector<std::string> groups;
  for (auto& p : ps) {
    std::string id = p.id;
    std::unique_ptr<Page> page;
    if (id == "now") page = makeNowPlayingPage(*this);
    else if (id == "sound") page = makeSoundPage(*this);
    else if (id == "settings") page = makeSettingsPage(*this);
    else page = makeStationListPage(*this, id);
    pages_.push_back(std::move(page));
    if (std::find(groups.begin(), groups.end(), std::string(p.group)) == groups.end()) groups.push_back(p.group);
  }
  treeItems_.assign(ps.size(), nullptr);
  for (size_t g = 0; g < groups.size(); ++g) {
    std::wstring gname = u16(groups[g]);
    TVINSERTSTRUCTW is{};
    is.hParent = TVI_ROOT;
    is.hInsertAfter = TVI_LAST;
    is.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE;
    is.item.pszText = &gname[0];
    is.item.lParam = -1 - (LPARAM)g;
    is.item.state = TVIS_BOLD | TVIS_EXPANDED;
    is.item.stateMask = TVIS_BOLD | TVIS_EXPANDED;
    HTREEITEM gi = TreeView_InsertItem(tree_, &is);
    groupItems_.push_back(gi);
    for (size_t i = 0; i < ps.size(); ++i) {
      if (groups[g] != ps[i].group) continue;
      std::wstring t = u16(ps[i].title);
      TVINSERTSTRUCTW ci{};
      ci.hParent = gi;
      ci.hInsertAfter = TVI_LAST;
      ci.item.mask = TVIF_TEXT | TVIF_PARAM;
      ci.item.pszText = &t[0];
      ci.item.lParam = (LPARAM)i;
      treeItems_[i] = TreeView_InsertItem(tree_, &ci);
    }
    TreeView_Expand(tree_, gi, TVE_EXPAND);
  }

  bar_ = makePlayerBar(*this);
  bar_->create(main);
}

void App::buildMenu() {
  HMENU bar = CreateMenu();
  HMENU file = CreatePopupMenu();
  AppendMenuW(file, MF_STRING, IDM_EXIT, L"E&xit\tAlt+F4");
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)file, L"&File");

  HMENU play = CreatePopupMenu();
  AppendMenuW(play, MF_STRING, IDM_PLAYPAUSE, L"&Play/Pause\tCtrl+P");
  AppendMenuW(play, MF_STRING, IDM_STOP, L"&Stop\tCtrl+.");
  AppendMenuW(play, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(play, MF_STRING, IDM_PREV, L"Pre&vious Favorite\tCtrl+[");
  AppendMenuW(play, MF_STRING, IDM_NEXT, L"&Next Favorite\tCtrl+]");
  AppendMenuW(play, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(play, MF_STRING, IDM_VOLUP, L"Volume &Up\tCtrl+Up");
  AppendMenuW(play, MF_STRING, IDM_VOLDOWN, L"Volume &Down\tCtrl+Down");
  AppendMenuW(play, MF_STRING, IDM_MUTE, L"&Mute\tCtrl+0");
  AppendMenuW(play, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(play, MF_STRING, IDM_RECORD, L"&Record\tCtrl+R");
  AppendMenuW(play, MF_STRING, IDM_OPENRECFOLDER, L"Open Recordings &Folder");
  AppendMenuW(play, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(play, MF_STRING, IDM_WHATS, L"&What's Playing\tCtrl+I");
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)play, L"&Playback");

  stationMenu_ = CreatePopupMenu();
  AppendMenuW(stationMenu_, MF_STRING, IDM_ADDADDRESS, L"Add Station by Add&ress...\tCtrl+N");
  AppendMenuW(stationMenu_, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(stationMenu_, MF_STRING, IDM_FAVORITE, L"&Add to Favorites\tCtrl+D");
  AppendMenuW(stationMenu_, MF_STRING, IDM_DETAILS, L"Station &Details...");
  AppendMenuW(stationMenu_, MF_STRING, IDM_COPYURL, L"&Copy Stream Address");
  AppendMenuW(stationMenu_, MF_STRING, IDM_WEBSITE, L"Open Station &Website");
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)stationMenu_, L"&Station");

  soundMenu_ = CreatePopupMenu();
  AppendMenuW(soundMenu_, MF_STRING, IDM_ORIGINAL, L"&Original Sound\tCtrl+B");
  AppendMenuW(soundMenu_, MF_SEPARATOR, 0, nullptr);
  // Type of radio -> Brand -> Model, as on Now Playing ("&" in a name must be doubled in a menu)
  const auto& profs = wd::radioProfiles();
  for (auto& type : wd::radioTypes()) {
    if (type == wd::kOriginalProfileId) continue;  // Original Sound is the first item
    std::string typeName = type;
    for (auto& c : wd::profileCategories())
      if (c.id == type) typeName = c.name;
    HMENU brands = CreatePopupMenu();
    for (auto& brand : wd::brandsOfType(type)) {
      HMENU models = CreatePopupMenu();
      UINT count = 0;
      for (size_t i : wd::modelsOf(type, brand)) {
        if (i >= (size_t)kProfileMenuMax) continue;
        std::wstring t = escapeAmp(u16(wd::modelLabel(profs[i])));
        MENUITEMINFOW mi{};
        mi.cbSize = sizeof mi;
        mi.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STRING;
        mi.fType = MFT_STRING | MFT_RADIOCHECK;
        mi.wID = (UINT)(IDM_PROFILE_BASE + (int)i);
        mi.dwTypeData = &t[0];
        InsertMenuItemW(models, count++, TRUE, &mi);
      }
      std::wstring bn = escapeAmp(u16(brand));
      AppendMenuW(brands, MF_POPUP, (UINT_PTR)models, bn.c_str());
    }
    std::wstring tn = escapeAmp(u16(typeName));
    AppendMenuW(soundMenu_, MF_POPUP, (UINT_PTR)brands, tn.c_str());
  }
  AppendMenuW(soundMenu_, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(soundMenu_, MF_STRING, IDM_RESETSOUND, L"Reset to &Factory Sound");
  int soundIdx = pageIndex("sound");
  if (soundIdx >= 0) AppendMenuW(soundMenu_, MF_STRING, (UINT_PTR)(IDM_PAGE_BASE + soundIdx), L"&Adjust Radio Sound...");
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)soundMenu_, L"S&ound");

  HMENU go = CreatePopupMenu();
  const auto& ps = wd::pages();
  std::string lastGroup;
  for (size_t i = 0; i < ps.size(); ++i) {
    if (!lastGroup.empty() && lastGroup != ps[i].group) AppendMenuW(go, MF_SEPARATOR, 0, nullptr);
    lastGroup = ps[i].group;
    std::wstring t = u16(ps[i].title);
    std::string key = ps[i].key;
    if (!key.empty()) t += L"\tCtrl+" + u16(key == "," ? std::string(",") : key);
    AppendMenuW(go, MF_STRING, (UINT_PTR)(IDM_PAGE_BASE + (int)i), t.c_str());
  }
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)go, L"&Go");

  HMENU help = CreatePopupMenu();
  AppendMenuW(help, MF_STRING, IDM_HELP, (u16(wd::kAppName) + L" &Help\tF1").c_str());
  AppendMenuW(help, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(help, MF_STRING, IDM_ABOUT, (L"&About " + u16(wd::kAppName)).c_str());
  AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, L"&Help");
  SetMenu(main, bar);
}

void App::buildAccelerators() {
  std::vector<ACCEL> acc;
  auto add = [&](BYTE mods, WORD key, int cmd) {
    ACCEL a;
    a.fVirt = (BYTE)(mods | FVIRTKEY);
    a.key = key;
    a.cmd = (WORD)cmd;
    acc.push_back(a);
  };
  const auto& ps = wd::pages();
  for (size_t i = 0; i < ps.size(); ++i) {
    std::string k = ps[i].key;
    if (k.size() != 1) continue;
    char c = k[0];
    WORD vk = 0;
    if (c >= '0' && c <= '9') vk = (WORD)c;
    else if (c >= 'A' && c <= 'Z') vk = (WORD)c;
    else if (c >= 'a' && c <= 'z') vk = (WORD)(c - 'a' + 'A');
    else if (c == ',') vk = VK_OEM_COMMA;
    else if (c == '.') vk = VK_OEM_PERIOD;
    if (vk) add(FCONTROL, vk, IDM_PAGE_BASE + (int)i);
  }
  add(FCONTROL, 'P', IDM_PLAYPAUSE);
  add(FCONTROL, VK_OEM_PERIOD, IDM_STOP);
  add(FCONTROL, VK_OEM_4, IDM_PREV);
  add(FCONTROL, VK_OEM_6, IDM_NEXT);
  add(FCONTROL, VK_UP, IDM_VOLUP);
  add(FCONTROL, VK_DOWN, IDM_VOLDOWN);
  add(FCONTROL, '0', IDM_MUTE);
  add(FCONTROL, 'D', IDM_FAVORITE);
  add(FCONTROL, 'I', IDM_WHATS);
  add(FCONTROL, 'B', IDM_ORIGINAL);
  add(FCONTROL, 'R', IDM_RECORD);
  add(FCONTROL, 'N', IDM_ADDADDRESS);
  add(0, VK_F1, IDM_HELP);
  add(0, VK_F6, IDM_NEXTPANE);
  add(FSHIFT, VK_F6, IDM_PREVPANE);
  accel_ = CreateAcceleratorTableW(acc.data(), (int)acc.size());
}

// A minimal UI Automation provider for the main window. Its only job is to make the window a
// "real" UIA window, so screen readers (NVDA in particular) accept the notifications raised on it.
// Every property comes from the window itself (the host provider); children stay as they are.
class MainUiaProvider : public IRawElementProviderSimple {
 public:
  using HostFn = HRESULT(WINAPI*)(HWND, IRawElementProviderSimple**);
  MainUiaProvider(HWND h, HostFn host) : hwnd_(h), host_(host) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (!ppv) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
      *ppv = static_cast<IRawElementProviderSimple*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&ref_); }
  ULONG STDMETHODCALLTYPE Release() override {
    LONG r = InterlockedDecrement(&ref_);
    if (r == 0) delete this;
    return (ULONG)r;
  }
  HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* o) override {
    if (!o) return E_POINTER;
    *o = (ProviderOptions)(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID, IUnknown** p) override {
    if (!p) return E_POINTER;
    *p = nullptr;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID, VARIANT* v) override {
    if (!v) return E_POINTER;
    VariantInit(v);  // VT_EMPTY: the window's own value is used
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** p) override {
    if (!p) return E_POINTER;
    *p = nullptr;
    HWND h = hwnd_;
    if (!host_ || !h || !IsWindow(h)) return S_OK;
    return host_(h, p);
  }
  void detach() { hwnd_ = nullptr; }

 private:
  virtual ~MainUiaProvider() {}
  LONG ref_ = 1;
  HWND hwnd_;
  HostFn host_;
};

void App::loadAnnouncers() {
  // NVDA's controller client, if a tester drops it next to the exe (64-bit name first).
  std::wstring dir = exeDir();
  for (const wchar_t* name : {L"\\nvdaControllerClient64.dll", L"\\nvdaControllerClient.dll"}) {
    nvdaLib_ = LoadLibraryExW((dir + name).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (nvdaLib_) break;
  }
  if (nvdaLib_) {
    nvdaTest_ = procAddress<decltype(nvdaTest_)>(nvdaLib_, "nvdaController_testIfRunning");
    nvdaSpeak_ = procAddress<decltype(nvdaSpeak_)>(nvdaLib_, "nvdaController_speakText");
    if (nvdaTest_ && nvdaSpeak_) wd::logf("Windows: NVDA controller client found next to the exe");
  }
  // UI Automation notifications (Windows 10 1709 and later): Narrator, NVDA, JAWS.
  uiaLib_ = LoadLibraryExW(L"UIAutomationCore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (uiaLib_) {
    uiaHost_ = procAddress<decltype(uiaHost_)>(uiaLib_, "UiaHostProviderFromHwnd");
    uiaRaise_ = procAddress<decltype(uiaRaise_)>(uiaLib_, "UiaRaiseNotificationEvent");
    uiaReturn_ = procAddress<decltype(uiaReturn_)>(uiaLib_, "UiaReturnRawElementProvider");
    if (uiaHost_ && uiaReturn_) uiaProvider_ = new MainUiaProvider(main, uiaHost_);
  }
  if (!uiaRaise_) wd::logf("Windows: UI Automation notifications are not available (Windows 10 1709 or later needed)");
}

void App::announce(const std::string& text) {
  if (text.empty() || !main) return;
  std::wstring w = u16(text);
  if (nvdaTest_ && nvdaSpeak_ && nvdaTest_() == 0) {
    nvdaSpeak_(w.c_str());
    return;
  }
  if (!uiaRaise_) return;
  IRawElementProviderSimple* prov = uiaProvider_;
  bool hosted = false;
  if (!prov && uiaHost_) {
    if (FAILED(uiaHost_(main, &prov))) prov = nullptr;
    hosted = prov != nullptr;
  }
  if (!prov) return;
  BSTR s = SysAllocString(w.c_str());
  BSTR act = SysAllocString(L"WorldDial.Announcement");
  HRESULT hr = uiaRaise_(prov, NotificationKind_Other, NotificationProcessing_ImportantAll, s, act);
  if (FAILED(hr)) wd::logf("Windows: announcement failed: %s", hrText(hr).c_str());
  SysFreeString(s);
  SysFreeString(act);
  if (hosted) prov->Release();
}

void App::setAccName(HWND h, const std::wstring& name) {
  if (!h) return;
  if (!accProps_) {
    if (accPropsTried_) return;
    accPropsTried_ = true;
    HRESULT hr = CoCreateInstance(kClsidAccPropServices, nullptr, CLSCTX_INPROC_SERVER, kIidAccPropServices,
                                  reinterpret_cast<void**>(&accProps_));
    if (FAILED(hr)) {
      wd::logf("Windows: accessible names are not available: %s", hrText(hr).c_str());
      accProps_ = nullptr;
      return;
    }
  }
  HRESULT hr = accProps_->SetHwndPropStr(h, (DWORD)OBJID_CLIENT, CHILDID_SELF, kPropIdAccName, name.c_str());
  if (FAILED(hr)) wd::logf("Windows: SetHwndPropStr failed: %s", hrText(hr).c_str());
}

void App::setFontRole(HWND h, int role) {
  SetPropW(h, kFontProp, (HANDLE)(INT_PTR)role);
  SendMessageW(h, WM_SETFONT, (WPARAM)fonts.get(role), TRUE);
}

// ---- pages --------------------------------------------------------------------------------------

int App::pageIndex(const std::string& id) const {
  const auto& ps = wd::pages();
  for (size_t i = 0; i < ps.size(); ++i)
    if (id == ps[i].id) return (int)i;
  return -1;
}

Page* App::currentPage() const { return page(current_); }

void App::showPageById(const std::string& id, bool focusPage) {
  int i = pageIndex(id);
  if (i >= 0) showPage(i, focusPage);
}

void App::showPage(int index, bool focusPage) {
  Page* np = page(index);
  if (!np) return;
  if (index != current_ || !np->hwnd()) {
    if (!np->hwnd()) {
      np->create(host_);
      applyThemeTo(np->hwnd());
    }
    Page* old = currentPage();
    HWND f = GetFocus();
    bool focusWasInOld = old && f && IsChild(old->hwnd(), f);
    if (np->id() == "now" && bar_ && f && IsChild(bar_->hwnd(), f)) focusWasInOld = true;  // the bar hides
    if (old && old != np) {
      old->onHide();
      ShowWindow(old->hwnd(), SW_HIDE);
    }
    current_ = index;
    scrollY_ = 0;
    ShowWindow(bar_->hwnd(), np->id() == "now" ? SW_HIDE : SW_SHOW);
    layout();
    ShowWindow(np->hwnd(), SW_SHOW);
    np->onShow();
    np->onTick(core.player().status());
    core.library().settings.lastPage = np->id();
    if (focusWasInOld && !focusPage) focusPage = true;  // never leave focus on a hidden page
  }
  syncTree(index);
  if (focusPage) {
    HWND f = np->firstFocus();
    if (!f || !IsWindowVisible(f) || !IsWindowEnabled(f)) f = GetNextDlgTabItem(np->hwnd(), nullptr, FALSE);
    if (f) SetFocus(f);
  }
}

void App::syncTree(int index) {
  if (index < 0 || index >= (int)treeItems_.size() || !treeItems_[(size_t)index]) return;
  HTREEITEM sel = TreeView_GetSelection(tree_);
  if (sel == treeItems_[(size_t)index]) return;
  // A group heading showing its first page counts as in sync.
  if (sel) {
    TVITEMW it{};
    it.mask = TVIF_PARAM;
    it.hItem = sel;
    if (TreeView_GetItem(tree_, &it) && it.lParam < 0) {
      HTREEITEM child = TreeView_GetChild(tree_, sel);
      if (child == treeItems_[(size_t)index]) return;
    }
  }
  syncingTree_ = true;
  TreeView_SelectItem(tree_, treeItems_[(size_t)index]);
  syncingTree_ = false;
}

void App::relayout() { layoutPage(); }

void App::layout() {
  if (!main || !tree_ || !host_) return;
  RECT rc;
  GetClientRect(main, &rc);
  int sw = S(236);
  Page* p = currentPage();
  bool barVisible = bar_ && p && p->id() != "now";
  int bh = barVisible ? S(84) : 0;
  MoveWindow(tree_, 0, 0, sw, rc.bottom, TRUE);
  MoveWindow(host_, sw + 1, 0, std::max(0, (int)rc.right - sw - 1), std::max(0, (int)rc.bottom - bh), TRUE);
  if (barVisible) {
    MoveWindow(bar_->hwnd(), sw + 1, rc.bottom - bh, std::max(0, (int)rc.right - sw - 1), bh, TRUE);
    bar_->layout(std::max(0, (int)rc.right - sw - 1), bh);
  }
  layoutPage();
  InvalidateRect(main, nullptr, FALSE);
}

void App::layoutPage() {
  Page* p = currentPage();
  if (!p || !p->hwnd() || inLayout_) return;
  inLayout_ = true;
  RECT rc;
  GetClientRect(host_, &rc);
  int w = rc.right, h = rc.bottom;
  int content = p->layout(w, h);
  bool need = content > h + 1;
  if (need != scrollShown_) {
    scrollShown_ = need;
    ShowScrollBar(host_, SB_VERT, need);
    GetClientRect(host_, &rc);
    w = rc.right;
    h = rc.bottom;
    content = p->layout(w, h);
  }
  contentH_ = std::max(content, h);
  int maxY = std::max(0, contentH_ - h);
  scrollY_ = std::max(0, std::min(scrollY_, maxY));
  SCROLLINFO si{};
  si.cbSize = sizeof si;
  si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
  si.nMin = 0;
  si.nMax = contentH_ - 1;
  si.nPage = (UINT)std::max(1, h);
  si.nPos = scrollY_;
  SetScrollInfo(host_, SB_VERT, &si, TRUE);
  SetWindowPos(p->hwnd(), nullptr, 0, -scrollY_, w, contentH_, SWP_NOZORDER | SWP_NOACTIVATE);
  inLayout_ = false;
}

void App::setScroll(int y) {
  Page* p = currentPage();
  if (!p || !p->hwnd()) return;
  RECT rc;
  GetClientRect(host_, &rc);
  int maxY = std::max(0, contentH_ - (int)rc.bottom);
  y = std::max(0, std::min(y, maxY));
  if (y == scrollY_) return;
  scrollY_ = y;
  SetScrollPos(host_, SB_VERT, y, TRUE);
  SetWindowPos(p->hwnd(), nullptr, 0, -y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void App::scrollIntoView(HWND ctl) {
  Page* p = currentPage();
  if (!p || !p->hwnd() || !ctl || !IsChild(p->hwnd(), ctl) || !scrollShown_) return;
  RECT r;
  GetWindowRect(ctl, &r);
  MapWindowPoints(nullptr, p->hwnd(), reinterpret_cast<POINT*>(&r), 2);
  RECT hr;
  GetClientRect(host_, &hr);
  int vh = hr.bottom;
  int y = scrollY_;
  int margin = S(12);
  if (r.top - margin < y) y = r.top - margin;
  else if (r.bottom + margin > y + vh) y = std::min((int)r.top - margin, (int)r.bottom + margin - vh);
  setScroll(y);
}

// ---- window procedures ----------------------------------------------------------------------------

LRESULT CALLBACK App::MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
    reinterpret_cast<App*>(cs->lpCreateParams)->main = h;
  }
  App* app = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (app) return app->mainProc(msg, wp, lp);
  return DefWindowProcW(h, msg, wp, lp);
}

LRESULT App::mainProc(UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_SIZE:
      layout();
      return 0;
    case WM_GETMINMAXINFO: {
      auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
      mm->ptMinTrackSize.x = S(860);
      mm->ptMinTrackSize.y = S(580);
      return 0;
    }
    case WM_ERASEBKGND: {
      RECT rc;
      GetClientRect(main, &rc);
      FillRect((HDC)wp, &rc, theme.brWindow ? theme.brWindow : GetSysColorBrush(COLOR_WINDOW));
      return 1;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(main, &ps);
      RECT rc;
      GetClientRect(main, &rc);
      RECT line = {S(236), 0, S(236) + 1, rc.bottom};
      HBRUSH b = CreateSolidBrush(theme.border);
      FillRect(dc, &line, b);
      DeleteObject(b);
      EndPaint(main, &ps);
      return 0;
    }
    case WM_SETFOCUS:
      // Coming back to the window: put focus back where it was (not on the bare window).
      if (lastFocus_ && IsWindow(lastFocus_) && IsWindowVisible(lastFocus_) && IsChild(main, lastFocus_))
        SetFocus(lastFocus_);
      else if (tree_)
        SetFocus(tree_);
      return 0;
    case WM_COMMAND: {
      int id = LOWORD(wp);
      HWND ctl = (HWND)lp;
      if (ctl && GetParent(ctl) != main) {  // default-button clicks routed here by IsDialogMessage
        SendMessageW(GetParent(ctl), WM_COMMAND, wp, lp);
        return 0;
      }
      if (id == IDOK) {
        onActivateFocus();
        return 0;
      }
      if (id == IDCANCEL) return 0;
      onMenu(id);
      return 0;
    }
    case WM_NOTIFY: {
      auto* nm = reinterpret_cast<NMHDR*>(lp);
      if (nm->hwndFrom == tree_) {
        if (nm->code == TVN_SELCHANGEDW) {
          auto* tv = reinterpret_cast<NMTREEVIEWW*>(lp);
          if (syncingTree_) return 0;
          LPARAM v = tv->itemNew.lParam;
          if (v >= 0) {
            showPage((int)v, false);
          } else {
            HTREEITEM child = TreeView_GetChild(tree_, tv->itemNew.hItem);
            if (child) {
              TVITEMW it{};
              it.mask = TVIF_PARAM;
              it.hItem = child;
              if (TreeView_GetItem(tree_, &it) && it.lParam >= 0) showPage((int)it.lParam, false);
            }
          }
          return 0;
        }
        if (nm->code == TVN_ITEMEXPANDINGW) {
          auto* tv = reinterpret_cast<NMTREEVIEWW*>(lp);
          return (tv->action & TVE_COLLAPSE) ? TRUE : FALSE;  // groups always stay open
        }
      }
      break;
    }
    case WM_INITMENUPOPUP:
      onInitMenu((HMENU)wp);
      return 0;
    case WM_TIMER:
      if (wp == kTickTimer) onTick();
      return 0;
    case WM_APP_RUN:
      runQueued();
      return 0;
    case WM_APPCOMMAND: {
      switch (GET_APPCOMMAND_LPARAM(lp)) {
        case APPCOMMAND_MEDIA_PLAY_PAUSE:
          core.togglePlay();
          return TRUE;
        case APPCOMMAND_MEDIA_PLAY:
          if (!core.player().active()) core.togglePlay();
          return TRUE;
        case APPCOMMAND_MEDIA_PAUSE:
          if (core.player().active()) core.togglePlay();
          return TRUE;
        case APPCOMMAND_MEDIA_STOP:
          core.stop();
          return TRUE;
        case APPCOMMAND_MEDIA_NEXTTRACK:
          core.nextFavorite(1);
          return TRUE;
        case APPCOMMAND_MEDIA_PREVIOUSTRACK:
          core.nextFavorite(-1);
          return TRUE;
      }
      break;
    }
    case WM_DPICHANGED:
      // while placing the window at its saved size, keep that size (it is already in this DPI)
      onDpiChanged(HIWORD(wp), restoring_ ? nullptr : reinterpret_cast<RECT*>(lp));
      return 0;
    case WM_SETTINGCHANGE:
      if ((lp && lstrcmpiW(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0) || wp == SPI_SETHIGHCONTRAST)
        applyTheme();
      break;
    case WM_SYSCOLORCHANGE:
    case WM_THEMECHANGED:
      applyTheme();
      break;
    case WM_GETOBJECT:
      if (static_cast<long>(lp) == static_cast<long>(UiaRootObjectId) && uiaReturn_ && uiaProvider_)
        return uiaReturn_(main, wp, lp, uiaProvider_);
      break;
    case WM_CLOSE:
      if (closing_) return 0;
      closing_ = true;
      KillTimer(main, kTickTimer);
      saveWindowFrame();
      ShowWindow(main, SW_HIDE);  // shutting down can wait for a slow connection to time out
      core.shutdown();
      DestroyWindow(main);
      return 0;
    case WM_ENDSESSION:
      if (wp && !closing_) {
        closing_ = true;
        saveWindowFrame();
        core.shutdown();
      }
      return 0;
    case WM_DESTROY:
      postTarget_.store(nullptr);
      if (uiaReturn_) uiaReturn_(main, 0, 0, nullptr);
      if (uiaProvider_) {
        static_cast<MainUiaProvider*>(uiaProvider_)->detach();
        uiaProvider_->Release();
        uiaProvider_ = nullptr;
      }
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(main, msg, wp, lp);
}

LRESULT CALLBACK App::HostProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
  }
  App* app = reinterpret_cast<App*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (app) return app->hostProc(h, msg, wp, lp);
  return DefWindowProcW(h, msg, wp, lp);
}

LRESULT App::hostProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_SIZE:
      if (!inLayout_) layoutPage();
      return 0;
    case WM_ERASEBKGND: {
      RECT rc;
      GetClientRect(h, &rc);
      FillRect((HDC)wp, &rc, theme.brWindow ? theme.brWindow : GetSysColorBrush(COLOR_WINDOW));
      return 1;
    }
    case WM_VSCROLL: {
      SCROLLINFO si{};
      si.cbSize = sizeof si;
      si.fMask = SIF_ALL;
      GetScrollInfo(h, SB_VERT, &si);
      int y = scrollY_;
      switch (LOWORD(wp)) {
        case SB_LINEUP: y -= S(40); break;
        case SB_LINEDOWN: y += S(40); break;
        case SB_PAGEUP: y -= (int)si.nPage; break;
        case SB_PAGEDOWN: y += (int)si.nPage; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: y = si.nTrackPos; break;
        case SB_TOP: y = 0; break;
        case SB_BOTTOM: y = contentH_; break;
      }
      setScroll(y);
      return 0;
    }
    case WM_MOUSEWHEEL:
      if (scrollShown_) setScroll(scrollY_ - GET_WHEEL_DELTA_WPARAM(wp) * S(48) / WHEEL_DELTA);
      return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK App::PanelProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_NCCREATE) {
    auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
  }
  Page* p = reinterpret_cast<Page*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  App* app = g_app;
  if (!p || !app) return DefWindowProcW(h, msg, wp, lp);
  switch (msg) {
    case WM_COMMAND:
      if (p->onCommand(LOWORD(wp), HIWORD(wp), (HWND)lp)) return 0;
      break;
    case WM_NOTIFY: {
      auto* nm = reinterpret_cast<NMHDR*>(lp);
      if (nm->code == NM_CUSTOMDRAW && app->theme.dark && !app->theme.highContrast) {
        wchar_t cls[32] = {0};
        GetClassNameW(nm->hwndFrom, cls, 32);
        if (lstrcmpiW(cls, WC_BUTTONW) == 0) {
          LONG type = GetWindowLongW(nm->hwndFrom, GWL_STYLE) & BS_TYPEMASK;
          if (type == BS_AUTOCHECKBOX || type == BS_CHECKBOX)
            return app->customDrawCheck(p, reinterpret_cast<NMCUSTOMDRAW*>(lp));
        }
      }
      LRESULT r = 0;
      if (p->onNotify(nm, r)) return r;
      break;
    }
    case WM_HSCROLL:
      if (lp) p->onHScroll((HWND)lp, LOWORD(wp));
      return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
      LRESULT r = app->ctlColor(p, msg, (HDC)wp, (HWND)lp);
      if (r) return r;
      break;
    }
    case WM_ERASEBKGND: {
      // Background, cards, logo and meters, drawn off-screen for the dirty part only (no flicker).
      HDC dc = (HDC)wp;
      RECT rc, clip;
      GetClientRect(h, &rc);
      if (GetClipBox(dc, &clip) == NULLREGION || IsRectEmpty(&clip)) return 1;
      int w = clip.right - clip.left, hh = clip.bottom - clip.top;
      HDC mem = CreateCompatibleDC(dc);
      HBITMAP bmp = mem ? CreateCompatibleBitmap(dc, w, hh) : nullptr;
      if (!bmp) {
        if (mem) DeleteDC(mem);
        HBRUSH b = CreateSolidBrush(p->background());
        FillRect(dc, &rc, b);
        DeleteObject(b);
        p->paint(dc, rc);
        return 1;
      }
      HGDIOBJ old = SelectObject(mem, bmp);
      SetViewportOrgEx(mem, -clip.left, -clip.top, nullptr);
      HBRUSH b = CreateSolidBrush(p->background());
      FillRect(mem, &clip, b);
      DeleteObject(b);
      p->paint(mem, rc);
      SetViewportOrgEx(mem, 0, 0, nullptr);
      BitBlt(dc, clip.left, clip.top, w, hh, mem, 0, 0, SRCCOPY);
      SelectObject(mem, old);
      DeleteObject(bmp);
      DeleteDC(mem);
      return 1;
    }
    case WM_PRINTCLIENT:
      return 0;
    case WM_CONTEXTMENU:
      p->onContextMenu((HWND)wp, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
      return 0;
    case WM_TIMER:
      p->onTimer(wp);
      return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

LRESULT App::ctlColor(Page* p, UINT msg, HDC dc, HWND ctl) {
  bool card = p && (p->onCard(ctl) || p->background() == theme.card);
  COLORREF bg = card ? theme.card : theme.window;
  HBRUSH br = card ? theme.brCard : theme.brWindow;
  switch (msg) {
    case WM_CTLCOLORSTATIC:
      SetTextColor(dc, (p && p->isSecondary(ctl)) ? theme.secondary : theme.text);
      SetBkColor(dc, bg);
      return (LRESULT)br;
    case WM_CTLCOLORBTN:
      SetBkColor(dc, bg);
      return (LRESULT)br;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
      if (theme.dark) {
        SetTextColor(dc, theme.text);
        SetBkColor(dc, theme.input);
        return (LRESULT)theme.brInput;
      }
      return 0;
  }
  return 0;
}

// Dark mode only: themed check boxes draw black text, so draw box + text here (still a real check box).
LRESULT App::customDrawCheck(Page* p, NMCUSTOMDRAW* cd) {
  if (cd->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
  HWND h = cd->hdr.hwndFrom;
  HDC dc = cd->hdc;
  RECT rc = cd->rc;
  bool card = p && p->onCard(h);
  FillRect(dc, &rc, card ? theme.brCard : theme.brWindow);
  LRESULT check = SendMessageW(h, BM_GETCHECK, 0, 0);
  bool enabled = IsWindowEnabled(h) != FALSE;
  bool hot = (cd->uItemState & CDIS_HOT) != 0;
  bool pressed = (cd->uItemState & CDIS_SELECTED) != 0;
  int state = check == BST_CHECKED ? (enabled ? (pressed ? CBS_CHECKEDPRESSED : hot ? CBS_CHECKEDHOT : CBS_CHECKEDNORMAL)
                                              : CBS_CHECKEDDISABLED)
                                   : (enabled ? (pressed ? CBS_UNCHECKEDPRESSED : hot ? CBS_UNCHECKEDHOT : CBS_UNCHECKEDNORMAL)
                                              : CBS_UNCHECKEDDISABLED);
  HTHEME th = OpenThemeData(h, L"BUTTON");
  SIZE box{S(13), S(13)};
  if (th) GetThemePartSize(th, dc, BP_CHECKBOX, state, nullptr, TS_DRAW, &box);
  RECT b = {rc.left, rc.top + (rc.bottom - rc.top - box.cy) / 2, rc.left + box.cx, 0};
  b.bottom = b.top + box.cy;
  if (th) {
    DrawThemeBackground(th, dc, BP_CHECKBOX, state, &b, nullptr);
    CloseThemeData(th);
  } else {
    DrawFrameControl(dc, &b, DFC_BUTTON, DFCS_BUTTONCHECK | (check == BST_CHECKED ? DFCS_CHECKED : 0));
  }
  std::wstring text = windowText(h);
  HFONT f = (HFONT)SendMessageW(h, WM_GETFONT, 0, 0);
  HGDIOBJ old = SelectObject(dc, f);
  SetBkMode(dc, TRANSPARENT);
  SetTextColor(dc, enabled ? theme.text : theme.secondary);
  RECT t = rc;
  t.left = b.right + S(6);
  DrawTextW(dc, text.c_str(), (int)text.size(), &t, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
  if ((cd->uItemState & CDIS_FOCUS) && !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
    RECT calc = t;
    DrawTextW(dc, text.c_str(), (int)text.size(), &calc, DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT);
    RECT fr = {t.left - 2, t.top + (t.bottom - t.top - (calc.bottom - calc.top)) / 2 - 1, t.left + (calc.right - calc.left) + 2, 0};
    fr.bottom = fr.top + (calc.bottom - calc.top) + 2;
    SetTextColor(dc, theme.text);
    DrawFocusRect(dc, &fr);
  }
  SelectObject(dc, old);
  return CDRF_SKIPDEFAULT;
}

void App::applyThemeTo(HWND root) {
  struct Ctx {
    App* app;
  } ctx{this};
  auto apply = [](HWND h, LPARAM lp) -> BOOL {
    App* a = reinterpret_cast<Ctx*>(lp)->app;
    const Theme& t = a->theme;
    bool d = t.dark;
    wchar_t cls[64] = {0};
    GetClassNameW(h, cls, 64);
    if (lstrcmpiW(cls, WC_LISTVIEWW) == 0) {
      ListView_SetBkColor(h, t.card);
      ListView_SetTextBkColor(h, t.card);
      ListView_SetTextColor(h, t.text);
      if (!t.highContrast) SetWindowTheme(h, d ? L"DarkMode_Explorer" : L"Explorer", nullptr);
      HWND hd = ListView_GetHeader(h);
      if (hd && !t.highContrast) SetWindowTheme(hd, d ? L"DarkMode_ItemsView" : L"Explorer", nullptr);
    } else if (lstrcmpiW(cls, WC_TREEVIEWW) == 0) {
      TreeView_SetBkColor(h, t.sidebar);
      TreeView_SetTextColor(h, t.text);
      if (!t.highContrast) SetWindowTheme(h, d ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    } else if (lstrcmpiW(cls, WC_BUTTONW) == 0) {
      SetWindowTheme(h, d ? L"DarkMode_Explorer" : nullptr, nullptr);
    } else if (lstrcmpiW(cls, WC_COMBOBOXW) == 0 || lstrcmpiW(cls, WC_EDITW) == 0) {
      SetWindowTheme(h, d ? L"DarkMode_CFD" : nullptr, nullptr);
    } else if (lstrcmpiW(cls, L"WorldDialHost") == 0) {
      SetWindowTheme(h, d ? L"DarkMode_Explorer" : nullptr, nullptr);
    }
    InvalidateRect(h, nullptr, TRUE);
    return TRUE;
  };
  if (root == main) {
    HWND tr = tree_;
    if (tr) apply(tr, (LPARAM)&ctx);
  }
  EnumChildWindows(root, apply, (LPARAM)&ctx);
}

void App::applyTheme() {
  if (!main) return;
  theme.build(core.library().settings.theme);
  BOOL darkBar = theme.dark ? TRUE : FALSE;
  if (FAILED(DwmSetWindowAttribute(main, 20, &darkBar, sizeof darkBar)))
    DwmSetWindowAttribute(main, 19, &darkBar, sizeof darkBar);
  applyThemeTo(main);
  RedrawWindow(main, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
}

void App::onDpiChanged(int newDpi, const RECT* suggested) {
  dpi = newDpi > 0 ? newDpi : 96;
  fonts.build(dpi);
  EnumChildWindows(
      main,
      [](HWND h, LPARAM) -> BOOL {
        int role = (int)(INT_PTR)GetPropW(h, kFontProp);
        if (role && g_app) SendMessageW(h, WM_SETFONT, (WPARAM)g_app->fonts.get(role), TRUE);
        return TRUE;
      },
      0);
  TreeView_SetItemHeight(tree_, S(32));
  TreeView_SetIndent(tree_, S(14));
  for (auto& p : pages_)
    if (p->hwnd()) p->onDpiChanged();
  if (bar_) bar_->onDpiChanged();
  if (suggested)
    SetWindowPos(main, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                 suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
  layout();
}

// ---- commands -----------------------------------------------------------------------------------

// true when the menu holds the command id / the submenu, at any depth
static bool menuHoldsId(HMENU m, UINT id) {
  int n = GetMenuItemCount(m);
  for (int i = 0; i < n; ++i) {
    HMENU sub = GetSubMenu(m, i);
    if (sub ? menuHoldsId(sub, id) : GetMenuItemID(m, i) == id) return true;
  }
  return false;
}

static bool menuHoldsMenu(HMENU m, HMENU want) {
  int n = GetMenuItemCount(m);
  for (int i = 0; i < n; ++i) {
    HMENU sub = GetSubMenu(m, i);
    if (sub && (sub == want || menuHoldsMenu(sub, want))) return true;
  }
  return false;
}

void App::onMenu(int id) {
  if (id >= IDM_PAGE_BASE && id < IDM_PAGE_BASE + 100) {
    showPage(id - IDM_PAGE_BASE, true);
    return;
  }
  if (id >= IDM_PROFILE_BASE && id < IDM_PROFILE_BASE + kProfileMenuMax) {
    const auto& profs = wd::radioProfiles();
    size_t i = (size_t)(id - IDM_PROFILE_BASE);
    if (i < profs.size()) {
      core.selectProfile(profs[i].id);
      announce(radioAnnouncement(profs[i].id));
    }
    return;
  }
  wd::Station s;
  switch (id) {
    case IDM_EXIT: PostMessageW(main, WM_CLOSE, 0, 0); break;
    case IDM_PLAYPAUSE: core.togglePlay(); break;
    case IDM_STOP:
      core.stop();
      announce("Stopped.");
      break;
    case IDM_PREV: core.nextFavorite(-1); break;
    case IDM_NEXT: core.nextFavorite(1); break;
    case IDM_VOLUP: core.nudgeVolume(0.05f); break;
    case IDM_VOLDOWN: core.nudgeVolume(-0.05f); break;
    case IDM_MUTE: core.toggleMute(); break;
    case IDM_WHATS: announce(core.describeNowPlaying()); break;
    case IDM_RECORD: core.toggleRecording(); break;
    case IDM_OPENRECFOLDER: core.openRecordingsFolder(); break;
    case IDM_ADDADDRESS: addStationByAddress(*this, main); break;
    case IDM_FAVORITE:
      if (targetStation(s)) toggleFavorite(s);
      else announce("Choose a station first.");
      break;
    case IDM_DETAILS:
      if (targetStation(s)) stationDetails(s);
      break;
    case IDM_COPYURL:
      if (targetStation(s)) copyStreamAddress(s);
      break;
    case IDM_WEBSITE:
      if (targetStation(s)) openWebsite(s);
      break;
    case IDM_ORIGINAL: core.toggleOriginalSound(); break;
    case IDM_RESETSOUND:
      core.resetAdjustments();
      announce("The radio sound is back to how it was sold.");
      break;
    case IDM_HELP: showHelp(main, wd::helpText(false)); break;
    case IDM_ABOUT: {
      std::wstring name = u16(wd::kAppName);
      std::wstring t = name + L" " + u16(wd::kAppVersion) +
                       L"\n\nLive radio from all over the world, with the sound of real radios.\n\n"
                       L"Stations: the radio-browser.info directory (free and open), plus " +
                       u16(wd::catalogSummary()) + L".\n"
                       L"Your favorites and settings: " +
                       u16(core.library().path());
      MessageBoxW(main, t.c_str(), (L"About " + name).c_str(), MB_OK | MB_ICONINFORMATION);
      break;
    }
    case IDM_NEXTPANE: cyclePane(1); break;
    case IDM_PREVPANE: cyclePane(-1); break;
  }
}

void App::onInitMenu(HMENU m) {
  if (m == stationMenu_) {
    wd::Station s;
    bool have = targetStation(s);
    bool fav = have && core.library().isFavorite(s);
    std::wstring t = fav ? L"&Remove from Favorites\tCtrl+D" : L"&Add to Favorites\tCtrl+D";
    ModifyMenuW(m, IDM_FAVORITE, MF_BYCOMMAND | MF_STRING, IDM_FAVORITE, t.c_str());
    UINT en = have ? MF_ENABLED : MF_GRAYED;
    EnableMenuItem(m, IDM_FAVORITE, MF_BYCOMMAND | en);
    EnableMenuItem(m, IDM_DETAILS, MF_BYCOMMAND | en);
    EnableMenuItem(m, IDM_COPYURL, MF_BYCOMMAND | en);
    EnableMenuItem(m, IDM_WEBSITE, MF_BYCOMMAND | ((have && !s.homepage.empty()) ? MF_ENABLED : MF_GRAYED));
    return;
  }
  const auto& set = core.library().settings;
  if (GetMenuState(m, IDM_RECORD, MF_BYCOMMAND) != (UINT)-1) {
    const wchar_t* t = core.isRecording() ? L"Stop &Recording\tCtrl+R" : L"&Record\tCtrl+R";
    ModifyMenuW(m, IDM_RECORD, MF_BYCOMMAND | MF_STRING, IDM_RECORD, t);
  }
  CheckMenuItem(m, IDM_MUTE, MF_BYCOMMAND | (set.muted ? MF_CHECKED : MF_UNCHECKED));
  CheckMenuItem(m, IDM_ORIGINAL, MF_BYCOMMAND | (set.bypass ? MF_CHECKED : MF_UNCHECKED));
  // In the Sound menu, check the playing radio's model, and its brand and type on the way to it.
  if (m != soundMenu_ && !menuHoldsMenu(soundMenu_, m)) return;
  const auto& profs = wd::radioProfiles();
  UINT curId = 0;
  for (size_t k = 0; k < profs.size() && k < (size_t)kProfileMenuMax; ++k)
    if (profs[k].id == set.profileId) curId = (UINT)(IDM_PROFILE_BASE + (int)k);
  int n = GetMenuItemCount(m);
  for (int i = 0; i < n; ++i) {
    if (HMENU sub = GetSubMenu(m, i)) {
      bool on = curId && menuHoldsId(sub, curId);
      CheckMenuItem(m, (UINT)i, MF_BYPOSITION | (on ? MF_CHECKED : MF_UNCHECKED));
      continue;
    }
    UINT id = GetMenuItemID(m, i);
    if (id >= (UINT)IDM_PROFILE_BASE && id < (UINT)(IDM_PROFILE_BASE + kProfileMenuMax))
      CheckMenuItem(m, id, MF_BYCOMMAND | (id == curId ? MF_CHECKED : MF_UNCHECKED));
  }
}

void App::onActivateFocus() {
  HWND f = GetFocus();
  if (!f) return;
  if (f == tree_) {
    Page* p = currentPage();
    if (!p) return;
    HWND t = p->firstFocus();
    if (!t || !IsWindowVisible(t) || !IsWindowEnabled(t)) t = GetNextDlgTabItem(p->hwnd(), nullptr, FALSE);
    if (t) SetFocus(t);
    return;
  }
  wchar_t cls[32] = {0};
  GetClassNameW(f, cls, 32);
  if (lstrcmpiW(cls, WC_BUTTONW) == 0) {
    LONG type = GetWindowLongW(f, GWL_STYLE) & BS_TYPEMASK;
    if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) SendMessageW(f, BM_CLICK, 0, 0);
    return;
  }
  Page* owner = (bar_ && IsChild(bar_->hwnd(), f)) ? bar_.get() : currentPage();
  if (owner) owner->onEnter(f);
}

void App::cyclePane(int dir) {
  HWND f = GetFocus();
  Page* p = currentPage();
  bool barVisible = bar_ && IsWindowVisible(bar_->hwnd());
  int cur = 0;
  if (p && f && IsChild(p->hwnd(), f)) cur = 1;
  else if (barVisible && f && IsChild(bar_->hwnd(), f)) cur = 2;
  int n = barVisible ? 3 : 2;
  int next = (cur + (dir > 0 ? 1 : n - 1)) % n;
  if (next == 0) {
    SetFocus(tree_);
  } else if (next == 1 && p) {
    HWND t = p->firstFocus();
    if (!t || !IsWindowVisible(t) || !IsWindowEnabled(t)) t = GetNextDlgTabItem(p->hwnd(), nullptr, FALSE);
    if (t) SetFocus(t);
  } else if (next == 2) {
    HWND t = GetNextDlgTabItem(bar_->hwnd(), nullptr, FALSE);
    if (t) SetFocus(t);
  }
}

void App::onTick() {
  if (closing_) return;
  std::vector<std::string> lines = core.tick();
  if (!lines.empty()) {
    std::string all;
    for (auto& l : lines) {
      if (l.empty()) continue;
      if (!all.empty()) all += " ";
      all += l;
    }
    announce(all);
  }
  wd::PlayerStatus st = core.player().status();
  uint64_t v = core.library().version();
  if (v != libVersion_) {
    libVersion_ = v;
    for (auto& p : pages_)
      if (p->hwnd()) p->onLibraryChanged();
    if (bar_) bar_->onLibraryChanged();
  }
  const auto& set = core.library().settings;
  wd::Adjustments a = core.adjustments();
  std::string sk = wd::format("%s|%d|%.3f|%.3f|%.3f|%.3f|%.3f|%d|%d|%.3f|%d", set.profileId.c_str(), set.bypass ? 1 : 0,
                              a.reception, a.tone, a.bass, a.noise, a.drive, a.room, a.battery, set.volume,
                              set.muted ? 1 : 0);
  if (sk != soundKey_) {
    soundKey_ = sk;
    for (auto& p : pages_)
      if (p->hwnd()) p->onSoundChanged();
    if (bar_) bar_->onSoundChanged();
  }
  if (bar_) bar_->onTick(st);
  if (Page* p = currentPage()) p->onTick(st);
  wd::Station cur = st.station.empty() ? core.currentStation() : st.station;
  std::string key = cur.key() + "|" + cur.favicon;
  if (key != logoKey_) {
    logoKey_ = key;
    requestLogo(cur);
  }
}

// ---- station actions ----------------------------------------------------------------------------

void App::playStation(const wd::Station& s) {
  if (s.empty()) return;
  core.play(s);
}

void App::toggleFavorite(const wd::Station& s) {
  if (s.empty()) return;
  if (core.library().isFavorite(s)) core.removeFavorite(s);
  else core.addFavorite(s);
}

void App::stationDetails(const wd::Station& s) { showStationDetails(*this, s); }

void App::copyStreamAddress(const wd::Station& s) {
  std::wstring url = u16(s.playUrl());
  if (url.empty()) return;
  if (!OpenClipboard(main)) {
    announce("Could not open the clipboard.");
    return;
  }
  EmptyClipboard();
  size_t bytes = (url.size() + 1) * sizeof(wchar_t);
  HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (g) {
    void* p = GlobalLock(g);
    memcpy(p, url.c_str(), bytes);
    GlobalUnlock(g);
    if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
  }
  CloseClipboard();
  announce("Stream address copied.");
}

void App::openWebsite(const wd::Station& s) {
  std::string url = wd::trim(s.homepage);
  if (!(wd::startsWith(wd::toLower(url), "http://") || wd::startsWith(wd::toLower(url), "https://"))) {
    announce("This station has no website listed.");
    return;
  }
  ShellExecuteW(main, L"open", u16(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool App::targetStation(wd::Station& out) {
  Page* p = currentPage();
  HWND f = GetFocus();
  if (p && f && IsChild(p->hwnd(), f) && p->selectedStation(out) && !out.empty()) return true;
  out = core.currentStation();
  return !out.empty();
}

void App::showStationMenu(HWND owner, int x, int y, const wd::Station& s) {
  if (s.empty()) return;
  HMENU m = CreatePopupMenu();
  bool fav = core.library().isFavorite(s);
  AppendMenuW(m, MF_STRING, IDM_CTX_PLAY, L"&Play");
  AppendMenuW(m, MF_STRING, IDM_CTX_FAV, fav ? L"&Remove from Favorites" : L"&Add to Favorites");
  AppendMenuW(m, MF_STRING, IDM_CTX_DETAILS, L"Station &Details...");
  AppendMenuW(m, MF_STRING, IDM_CTX_COPY, L"&Copy Stream Address");
  AppendMenuW(m, MF_STRING | (s.homepage.empty() ? MF_GRAYED : 0), IDM_CTX_WEB, L"Open Station &Website");
  SetMenuDefaultItem(m, IDM_CTX_PLAY, FALSE);
  int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, owner, nullptr);
  DestroyMenu(m);
  switch (cmd) {
    case IDM_CTX_PLAY: playStation(s); break;
    case IDM_CTX_FAV: toggleFavorite(s); break;
    case IDM_CTX_DETAILS: stationDetails(s); break;
    case IDM_CTX_COPY: copyStreamAddress(s); break;
    case IDM_CTX_WEB: openWebsite(s); break;
  }
}

// ---- shared directory data ------------------------------------------------------------------------

void App::loadFacets(int which) {
  if (loading_[which]) return;
  loading_[which] = true;
  auto res = std::make_shared<std::vector<wd::Facet>>();
  auto err = std::make_shared<std::string>();
  wd::Directory* d = &core.directory();
  core.runAsync(
      [d, which, res, err] {
        bool ok = which == 0 ? d->countries(*res, *err) : which == 1 ? d->tags(*res, *err, 400) : d->languages(*res, *err);
        if (!ok) {
          wd::logf("Windows: loading %s failed: %s", which == 0 ? "countries" : which == 1 ? "genres" : "languages",
                   err->c_str());
          res->clear();
        }
      },
      [this, which, res] {
        loading_[which] = false;
        if (!res->empty()) {
          if (which == 0) {
            countries = *res;
            countriesLoaded = true;
          } else if (which == 1) {
            tags = *res;
            tagsLoaded = true;
          } else {
            languages = *res;
            languagesLoaded = true;
          }
        }
        // Waiters run even after a failure (they show "could not load" and offer Try Again).
        std::vector<std::function<void()>> w;
        w.swap(waiting_[which]);
        for (auto& f : w)
          if (f) f();
      });
}

void App::withCountries(std::function<void()> then) {
  if (countriesLoaded) {
    if (then) then();
    return;
  }
  if (then) waiting_[0].push_back(std::move(then));
  loadFacets(0);
}

void App::withTags(std::function<void()> then) {
  if (tagsLoaded) {
    if (then) then();
    return;
  }
  if (then) waiting_[1].push_back(std::move(then));
  loadFacets(1);
}

void App::withLanguages(std::function<void()> then) {
  if (languagesLoaded) {
    if (then) then();
    return;
  }
  if (then) waiting_[2].push_back(std::move(then));
  loadFacets(2);
}

void App::withStates(const std::string& code, std::function<void(const std::vector<wd::Facet>&)> then) {
  if (code.empty()) {
    then(std::vector<wd::Facet>());
    return;
  }
  auto it = states_.find(code);
  if (it != states_.end()) {
    then(it->second);
    return;
  }
  auto res = std::make_shared<std::vector<wd::Facet>>();
  auto ok = std::make_shared<bool>(false);
  wd::Directory* d = &core.directory();
  core.runAsync(
      [d, code, res, ok] {
        std::string err;
        *ok = d->states(code, *res, err);
        if (!*ok) wd::logf("Windows: loading the states of %s failed: %s", code.c_str(), err.c_str());
      },
      [this, code, res, ok, then] {
        // Keep real regions only (the directory has stray entries with a single station).
        std::vector<wd::Facet> clean;
        for (auto& f : *res)
          if (!wd::trim(f.name).empty() && f.stationCount >= 2) clean.push_back(f);
        std::sort(clean.begin(), clean.end(), [](const wd::Facet& a, const wd::Facet& b) {
          const std::string& x = a.display.empty() ? a.name : a.display;
          const std::string& y = b.display.empty() ? b.name : b.display;
          return wd::toLower(x) < wd::toLower(y);
        });
        if (*ok) states_[code] = clean;
        then(clean);
      });
}

std::string App::countryName(const std::string& code) const {
  for (auto& c : countries)
    if (wd::iequals(c.code, code)) return c.display.empty() ? c.name : c.display;
  return code;
}

// ---- logo ---------------------------------------------------------------------------------------

// Runs on a worker thread: decodes any image Windows knows (PNG, JPEG, GIF, ICO, BMP, WebP with the
// codec installed) into a premultiplied 32-bit bitmap at most box x box, with rounded corners.
static HBITMAP decodeLogo(const std::string& bytes, int box, int& outW, int& outH) {
  HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  HBITMAP result = nullptr;
  do {
    ComPtr<IWICImagingFactory> f;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (FAILED(hr)) {
      wd::logf("Windows: WIC is not available: %s", hrText(hr).c_str());
      break;
    }
    ComPtr<IWICStream> s;
    if (FAILED(f->CreateStream(&s)) ||
        FAILED(s->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(bytes.data())), (DWORD)bytes.size())))
      break;
    ComPtr<IWICBitmapDecoder> d;
    if (FAILED(f->CreateDecoderFromStream(s.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &d))) break;
    UINT frames = 0;
    if (FAILED(d->GetFrameCount(&frames))) break;
    ComPtr<IWICBitmapFrameDecode> best;
    UINT bestW = 0;
    for (UINT i = 0; i < frames && i < 16; ++i) {  // icons hold several sizes: take the biggest
      ComPtr<IWICBitmapFrameDecode> fr;
      if (FAILED(d->GetFrame(i, &fr))) continue;
      UINT w = 0, h = 0;
      if (FAILED(fr->GetSize(&w, &h))) continue;
      if (w > bestW) {
        bestW = w;
        best = fr;
      }
    }
    if (!best) break;
    UINT w = 0, h = 0;
    best->GetSize(&w, &h);
    if (!w || !h || w > 8192 || h > 8192) break;
    double scale = std::min((double)box / w, (double)box / h);
    int tw = std::max(1, (int)std::lround(w * scale)), th = std::max(1, (int)std::lround(h * scale));
    ComPtr<IWICBitmapScaler> sc;
    if (FAILED(f->CreateBitmapScaler(&sc)) ||
        FAILED(sc->Initialize(best.Get(), (UINT)tw, (UINT)th,
                              scale < 1.0 ? WICBitmapInterpolationModeFant : WICBitmapInterpolationModeCubic)))
      break;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(f->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(sc.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeCustom)))
      break;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = tw;
    bi.bmiHeader.biHeight = -th;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) {
      if (bmp) DeleteObject(bmp);
      break;
    }
    if (FAILED(conv->CopyPixels(nullptr, (UINT)tw * 4, (UINT)tw * 4 * (UINT)th, static_cast<BYTE*>(bits)))) {
      DeleteObject(bmp);
      break;
    }
    // Round the corners: scale every channel (premultiplied) by the pixel's coverage.
    BYTE* px = static_cast<BYTE*>(bits);
    double r = std::max(2.0, std::min(tw, th) / 7.0);
    for (int y = 0; y < th; ++y) {
      for (int x = 0; x < tw; ++x) {
        double cx = x + 0.5, cy = y + 0.5, dx = 0, dy = 0;
        if (cx < r) dx = r - cx;
        else if (cx > tw - r) dx = cx - (tw - r);
        if (cy < r) dy = r - cy;
        else if (cy > th - r) dy = cy - (th - r);
        if (dx <= 0 || dy <= 0) continue;
        double cover = std::max(0.0, std::min(1.0, r - std::sqrt(dx * dx + dy * dy) + 0.5));
        if (cover >= 1.0) continue;
        BYTE* p = px + ((size_t)y * (size_t)tw + (size_t)x) * 4;
        for (int c = 0; c < 4; ++c) p[c] = (BYTE)std::lround(p[c] * cover);
      }
    }
    outW = tw;
    outH = th;
    result = bmp;
  } while (false);
  if (SUCCEEDED(init)) CoUninitialize();
  return result;
}

void App::requestLogo(const wd::Station& s) {
  int gen = ++logoGen_;
  if (logo) {
    DeleteObject(logo);
    logo = nullptr;
  }
  int now = pageIndex("now");
  if (Page* p = page(now))
    if (p->hwnd()) InvalidateRect(p->hwnd(), nullptr, TRUE);
  std::string url = wd::trim(s.favicon);
  std::string low = wd::toLower(url);
  if (url.empty() || !(wd::startsWith(low, "http://") || wd::startsWith(low, "https://"))) return;
  struct Result {
    HBITMAP bmp = nullptr;
    int w = 0, h = 0;
  };
  auto res = std::make_shared<Result>();
  int box = S(96);
  core.runAsync(
      [url, res, box] {
        wd::HttpRequest r;
        r.url = url;
        r.connectTimeoutMs = 6000;
        r.readTimeoutMs = 6000;
        std::string data, err;
        if (!wd::httpFetch(r, data, err, 1u << 20) || data.empty()) return;
        res->bmp = decodeLogo(data, box, res->w, res->h);
      },
      [this, gen, res, now] {
        if (gen != logoGen_ || closing_) {
          if (res->bmp) DeleteObject(res->bmp);
          return;
        }
        if (!res->bmp) return;
        if (logo) DeleteObject(logo);
        logo = res->bmp;
        logoW = res->w;
        logoH = res->h;
        if (Page* p = page(now))
          if (p->hwnd()) InvalidateRect(p->hwnd(), nullptr, TRUE);
      });
}

// ---- window frame -------------------------------------------------------------------------------

void App::saveWindowFrame() {
  WINDOWPLACEMENT wp{};
  wp.length = sizeof wp;
  if (!main || !GetWindowPlacement(main, &wp)) return;
  RECT r = wp.rcNormalPosition;
  bool maxed = wp.showCmd == SW_SHOWMAXIMIZED || (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED));
  core.library().settings.windowFrame =
      wd::format("%ld,%ld,%ld,%ld,%d", (long)r.left, (long)r.top, (long)r.right, (long)r.bottom, maxed ? 1 : 0);
}

// The saved position (GetWindowPlacement coordinates), if it still fits on a monitor.
static bool parseFrame(const std::string& f, RECT& rc, bool& maxed) {
  long l = 0, t = 0, r = 0, b = 0;
  int mx = 0;
  if (f.empty() || sscanf(f.c_str(), "%ld,%ld,%ld,%ld,%d", &l, &t, &r, &b, &mx) != 5) return false;
  if (r - l < 300 || b - t < 200 || r - l > 20000 || b - t > 20000) return false;
  rc = {l, t, r, b};
  maxed = mx != 0;
  return MonitorFromRect(&rc, MONITOR_DEFAULTTONULL) != nullptr;
}

void App::placeWindow(bool haveSaved, const RECT& saved, bool maxed, int showCmd) {
  restoring_ = true;
  bool minimized = showCmd == SW_SHOWMINIMIZED || showCmd == SW_MINIMIZE || showCmd == SW_SHOWMINNOACTIVE;
  if (haveSaved) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof wp;
    GetWindowPlacement(main, &wp);
    wp.rcNormalPosition = saved;
    wp.flags = 0;
    if (minimized) {
      wp.showCmd = SW_SHOWMINNOACTIVE;
      if (maxed) wp.flags = WPF_RESTORETOMAXIMIZED;
    } else {
      wp.showCmd = (UINT)((maxed || showCmd == SW_SHOWMAXIMIZED) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    }
    SetWindowPlacement(main, &wp);
  } else {
    // first start: a comfortable size, centred on the monitor the window was created on
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(main, MONITOR_DEFAULTTOPRIMARY), &mi);
    RECT wa = mi.rcWork;
    int w = std::min(S(1120), (int)(wa.right - wa.left) - S(40));
    int h = std::min(S(760), (int)(wa.bottom - wa.top) - S(40));
    SetWindowPos(main, nullptr, wa.left + ((wa.right - wa.left) - w) / 2, wa.top + ((wa.bottom - wa.top) - h) / 2, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(main, minimized ? SW_SHOWMINNOACTIVE : (showCmd == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL));
  }
  restoring_ = false;
  int newDpi = windowDpi(main);
  if (newDpi != dpi) onDpiChanged(newDpi, nullptr);
  layout();
}

}  // namespace wdw
