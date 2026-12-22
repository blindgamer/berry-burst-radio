// Berry Burst Radio for Windows — the Settings page. Every change is saved at once.
#include "ui.h"
#include "catalog.h"

#include <shobjidl.h>

#include <algorithm>
#include <cmath>

#include "platform.h"
#include "recorder.h"

namespace wdw {
namespace {

const int kBufferMs[] = {1500, 3000, 8000, 15000};

}  // namespace

class SettingsPage : public Page {
 public:
  explicit SettingsPage(App& a) : Page(a, "settings") {}

  void build() override {
    std::wstring app = u16(wd::kAppName);
    title_ = addStatic(L"Settings", FR_TITLE);
    subtitle_ = addStatic(L"Changes are saved as you make them.", FR_BODY);
    markSecondary(subtitle_);

    secStart_ = addStatic(L"Starting up", FR_SECTION);
    startLabel_ = addStatic(L"When " + app + L" opens", FR_BODY);
    startup_ = addCombo(L"When " + app + L" opens");
    fillCombo(startup_, {L"Show Now Playing with a Resume button", L"Resume the last station automatically"}, 0);

    secAnnounce_ = addStatic(L"Announcements", FR_SECTION);
    titles_ = addCheck(L"Announce song and show titles");
    status_ = addCheck(L"Announce connection changes");

    secPlayback_ = addStatic(L"Playback", FR_SECTION);
    bufferLabel_ = addStatic(L"Buffer", FR_BODY);
    buffer_ = addCombo(L"Buffer");
    fillCombo(buffer_, {L"Short (1.5 seconds)", L"Normal (3 seconds)", L"Long (8 seconds)", L"Very long (15 seconds)"}, 1);
    tuning_ = addCheck(L"Tuning sounds between stations");
    reconnect_ = addCheck(L"Reconnect automatically and follow stations that move or are taken over");
    checkFavs_ = addCheck(L"Check favorites for moved stations when " + app + L" opens");

    secRecord_ = addStatic(L"Recording", FR_SECTION);
    recWhatLabel_ = addStatic(L"Record", FR_BODY);
    recWhat_ = addCombo(L"Record");
    std::vector<std::wstring> whats, formats, kbps;
    for (int w = 0; w < 3; ++w) whats.push_back(u16(wd::recordWhatTitle((wd::RecordWhat)w)));
    for (int f = 0; f < 3; ++f) formats.push_back(u16(wd::recordFormatTitle((wd::RecordFormat)f)));
    for (int k : wd::kAacKbps)
      kbps.push_back(std::to_wstring(k) + L" kbps" + (k == 96 ? L" (smallest files)" : k == 192 ? L" (best)" : L""));
    fillCombo(recWhat_, whats, 0);
    recFormatLabel_ = addStatic(L"Format", FR_BODY);
    recFormat_ = addCombo(L"Format");
    fillCombo(recFormat_, formats, 0);
    recKbpsLabel_ = addStatic(L"AAC quality", FR_BODY);
    recKbps_ = addCombo(L"AAC quality");
    fillCombo(recKbps_, kbps, 3);
    recFolderLabel_ = addStatic(L"Save recordings in", FR_BODY);
    recFolder_ = addStatic(L"", FR_BODY, SS_PATHELLIPSIS | SS_NOPREFIX);
    recChoose_ = addButton(L"Choose Folder...");
    recOpen_ = addButton(L"Open Recordings Folder");
    recKeep_ = addCheck(L"When I change stations, go on recording the new station in a new file");
    recSplit_ = addCheck(L"Split recordings by song");
    recHelp_ = addStatic(L"Press Record on Now Playing (Ctrl+R) to start and stop. The station's stream exactly as sent "
                         L"is saved without any conversion, so Format and AAC quality don't apply to it. Split "
                         L"recordings by song saves each song in its own file, named after the song, in a folder for "
                         L"that recording; it goes by the song titles the station sends. Record only what you have "
                         L"the right to record.",
                         FR_SMALL);
    markSecondary(recHelp_);

    secWhere_ = addStatic(L"Where you are", FR_SECTION);
    countryLabel_ = addStatic(L"Country", FR_BODY);
    country_ = addCombo(L"Country");
    stateLabel_ = addStatic(L"State or region", FR_BODY);
    state_ = addCombo(L"State or region");
    mainsLabel_ = addStatic(L"Mains power hum", FR_BODY);
    mains_ = addCombo(L"Mains power hum");

    secLists_ = addStatic(L"Station lists", FR_SECTION);
    hideBroken_ = addCheck(L"Hide stations that fail the directory's checks");
    playable_ = addCheck(L"Only show stations " + app + L" can play");
    scanInternet_ = addCheck(L"Scan internet-only stations once a day: add new ones and follow moved streams");
    scanNow_ = addButton(L"Scan Internet Streams Now");
    scanStatus_ = addStatic(L"", FR_SMALL);

    secLook_ = addStatic(L"Appearance", FR_SECTION);
    themeLabel_ = addStatic(L"Theme", FR_BODY);
    theme_ = addCombo(L"Theme");
    fillCombo(theme_, {L"Follow Windows", L"Light", L"Dark"}, 0);

    footer_ = addStatic(L"", FR_SMALL);
    markSecondary(footer_);

    for (HWND h : {startLabel_, titles_, status_, bufferLabel_, tuning_, reconnect_, checkFavs_, recWhatLabel_,
                   recFormatLabel_, recKbpsLabel_, recFolderLabel_, recFolder_, recKeep_, recSplit_, recHelp_,
                   countryLabel_, stateLabel_, mainsLabel_, hideBroken_, playable_, scanInternet_, scanStatus_,
                   themeLabel_})
      markCard(h);
    load();
  }

  HWND firstFocus() override { return startup_; }

  int layout(int W, int H) override {
    int M = S(24), pad = S(20), x = M, right = std::max(x + S(420), std::min(W - M, x + S(860)));
    int y = M;
    int th = measureTextHeight(title_, right - x);
    place(title_, x, y, right - x, th);
    y += th + S(6);
    int sh = measureTextHeight(subtitle_, right - x);
    place(subtitle_, x, y, right - x, sh);
    y += sh + S(20);
    int lineH = measureTextHeight(startLabel_, 100000);
    int labelW = S(170), cx = x + pad + labelW + S(8);
    int comboW = std::max(S(200), std::min(S(380), right - pad - cx));
    cards_.clear();

    auto heading = [&](HWND h) {
      int hh = measureTextHeight(h, right - x);
      place(h, x, y, right - x, hh);
      y += hh + S(8);
    };
    auto beginCard = [&]() { return y; };
    auto endCard = [&](int top, int innerBottom) {
      cards_.push_back({x, top, right, innerBottom + pad});
      y = innerBottom + pad + S(22);
    };
    auto comboRow = [&](int& cy, HWND label, HWND combo) {
      place(label, x + pad, cy + S(5), labelW, lineH);
      place(combo, cx, cy, comboW, S(320));
      cy += S(30) + S(10);
    };
    auto checkRow = [&](int& cy, HWND check) {
      int w = std::min(right - pad - (x + pad), measureTextWidth(check) + S(30));
      place(check, x + pad, cy, w, S(24));
      cy += S(24) + S(8);
    };

    heading(secStart_);
    int top = beginCard(), cy = top + pad;
    comboRow(cy, startLabel_, startup_);
    endCard(top, cy - S(10));

    heading(secAnnounce_);
    top = beginCard();
    cy = top + pad;
    checkRow(cy, titles_);
    checkRow(cy, status_);
    endCard(top, cy - S(8));

    heading(secPlayback_);
    top = beginCard();
    cy = top + pad;
    comboRow(cy, bufferLabel_, buffer_);
    checkRow(cy, tuning_);
    checkRow(cy, reconnect_);
    checkRow(cy, checkFavs_);
    endCard(top, cy - S(8));

    heading(secRecord_);
    top = beginCard();
    cy = top + pad;
    {
      int wideW = std::max(comboW, std::min(S(560), right - pad - cx));
      place(recWhatLabel_, x + pad, cy + S(5), labelW, lineH);
      place(recWhat_, cx, cy, wideW, S(320));
      cy += S(30) + S(10);
      place(recFormatLabel_, x + pad, cy + S(5), labelW, lineH);
      place(recFormat_, cx, cy, wideW, S(320));
      cy += S(30) + S(10);
      comboRow(cy, recKbpsLabel_, recKbps_);
      place(recFolderLabel_, x + pad, cy, labelW, lineH);
      place(recFolder_, cx, cy, right - pad - cx, lineH);
      cy += lineH + S(10);
      cy = flowButtons({recChoose_, recOpen_}, cx, cy, right - pad) + S(12);
      checkRow(cy, recKeep_);
      checkRow(cy, recSplit_);
      int hw = right - pad - (x + pad);
      int hh = measureTextHeight(recHelp_, hw);
      place(recHelp_, x + pad, cy, hw, hh);
      cy += hh + S(8);
    }
    endCard(top, cy - S(8));

    heading(secWhere_);
    top = beginCard();
    cy = top + pad;
    comboRow(cy, countryLabel_, country_);
    comboRow(cy, stateLabel_, state_);
    comboRow(cy, mainsLabel_, mains_);
    endCard(top, cy - S(10));

    heading(secLists_);
    top = beginCard();
    cy = top + pad;
    checkRow(cy, hideBroken_);
    checkRow(cy, playable_);
    checkRow(cy, scanInternet_);
    cy = flowButtons({scanNow_}, x + pad, cy + S(2), right - pad) + S(8);
    {
      int sw = right - pad - (x + pad);
      int sh = measureTextHeight(scanStatus_, sw);
      place(scanStatus_, x + pad, cy, sw, sh);
      cy += sh + S(8);
    }
    endCard(top, cy - S(8));

    heading(secLook_);
    top = beginCard();
    cy = top + pad;
    comboRow(cy, themeLabel_, theme_);
    endCard(top, cy - S(10));

    int fh = measureTextHeight(footer_, right - x);
    place(footer_, x, y, right - x, fh);
    return y + fh + M;
  }

  void paint(HDC dc, const RECT& rc) override {
    for (auto& r : cards_) drawCard(dc, r);
  }

  void onTick(const wd::PlayerStatus&) override {
    if (++ticks_ % 8 == 0) showScanStatus();  // every two seconds or so
  }

  void onShow() override {
    load();
    app_.withCountries([this] { fillCountries(); });
  }

  bool onCommand(int id, int code, HWND ctl) override {
    if (loading_) return false;
    wd::Settings& s = app_.core.library().settings;
    if (code == BN_CLICKED && ctl == recChoose_) {
      chooseRecordingFolder();
      return true;
    }
    if (code == BN_CLICKED && ctl == recOpen_) {
      app_.core.openRecordingsFolder();
      return true;
    }
    if (code == BN_CLICKED && ctl == scanNow_) {
      app_.core.startInternetScan(true);
      showScanStatus();
      return true;
    }
    if (code == BN_CLICKED) {
      bool on = SendMessageW(ctl, BM_GETCHECK, 0, 0) == BST_CHECKED;
      if (ctl == titles_) s.announceTitles = on;
      else if (ctl == status_) s.announceStatus = on;
      else if (ctl == tuning_) s.tuningSounds = on;
      else if (ctl == reconnect_) s.autoReconnect = on;
      else if (ctl == checkFavs_) s.checkFavoritesAtStart = on;
      else if (ctl == hideBroken_) s.hideBroken = on;
      else if (ctl == playable_) s.playableOnly = on;
      else if (ctl == recKeep_) s.recordKeepGoing = on;
      else if (ctl == recSplit_) s.recordSplitBySong = on;
      else if (ctl == scanInternet_) s.scanInternetStreams = on;
      else return false;
      save();
      return true;
    }
    if (code != CBN_SELCHANGE) return false;
    if (ctl == startup_) {
      s.startup = comboIndex(startup_) == 1 ? wd::Settings::AutoResume : wd::Settings::ShowResume;
    } else if (ctl == buffer_) {
      int i = std::max(0, std::min(3, comboIndex(buffer_)));
      s.bufferMs = kBufferMs[i];
    } else if (ctl == country_) {
      int i = comboIndex(country_);
      std::string code;
      if (i > 0 && (size_t)(i - 1) < app_.countries.size()) code = app_.countries[(size_t)(i - 1)].code;
      else if (i > 0) code = s.homeCountry;  // the saved country, shown on its own while the list loads
      if (code != s.homeCountry) {
        s.homeCountry = code;
        s.homeState.clear();
        fillStates();
        fillMains();
      }
    } else if (ctl == state_) {
      int i = comboIndex(state_);
      s.homeState = (i > 0 && (size_t)(i - 1) < states_.size()) ? states_[(size_t)(i - 1)].name : "";
    } else if (ctl == recWhat_) {
      s.recordWhat = std::max(0, std::min(2, comboIndex(recWhat_)));
    } else if (ctl == recFormat_) {
      s.recordFormat = std::max(0, std::min(2, comboIndex(recFormat_)));
    } else if (ctl == recKbps_) {
      int i = std::max(0, std::min(3, comboIndex(recKbps_)));
      s.recordKbps = wd::kAacKbps[i];
    } else if (ctl == mains_) {
      int i = comboIndex(mains_);
      s.mainsHz = i == 1 ? 60 : i == 2 ? 50 : 0;
    } else if (ctl == theme_) {
      s.theme = std::max(0, std::min(2, comboIndex(theme_)));
      save();
      app_.applyTheme();
      return true;
    } else {
      return false;
    }
    save();
    return true;
  }

 private:
  void save() {
    app_.core.applySettings();
    app_.core.library().save();
  }

  // Puts the saved settings into the controls (no change notifications are acted on meanwhile).
  void load() {
    loading_ = true;
    const wd::Settings& s = app_.core.library().settings;
    SendMessageW(startup_, CB_SETCURSEL, s.startup == wd::Settings::AutoResume ? 1 : 0, 0);
    auto check = [](HWND h, bool on) { SendMessageW(h, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0); };
    check(titles_, s.announceTitles);
    check(status_, s.announceStatus);
    check(tuning_, s.tuningSounds);
    check(reconnect_, s.autoReconnect);
    check(checkFavs_, s.checkFavoritesAtStart);
    check(hideBroken_, s.hideBroken);
    check(playable_, s.playableOnly);
    int b = 0;
    for (int i = 0; i < 4; ++i)
      if (std::abs(kBufferMs[i] - s.bufferMs) < std::abs(kBufferMs[b] - s.bufferMs)) b = i;
    SendMessageW(buffer_, CB_SETCURSEL, (WPARAM)b, 0);
    SendMessageW(theme_, CB_SETCURSEL, (WPARAM)std::max(0, std::min(2, s.theme)), 0);
    SendMessageW(recWhat_, CB_SETCURSEL, (WPARAM)std::max(0, std::min(2, s.recordWhat)), 0);
    SendMessageW(recFormat_, CB_SETCURSEL, (WPARAM)std::max(0, std::min(2, s.recordFormat)), 0);
    int k = 3;
    for (int i = 0; i < 4; ++i)
      if (wd::kAacKbps[i] == s.recordKbps) k = i;
    SendMessageW(recKbps_, CB_SETCURSEL, (WPARAM)k, 0);
    check(recKeep_, s.recordKeepGoing);
    check(recSplit_, s.recordSplitBySong);
    check(scanInternet_, s.scanInternetStreams);
    showScanStatus();
    setTextIfChanged(recFolder_, u16(app_.core.recordingFolder()));
    fillCountries();
    fillMains();
    loading_ = false;
    updateFooter();
  }

  // What the internet stream scan did last, or how this one is going.
  void showScanStatus() {
    if (setTextIfChanged(scanStatus_, u16(app_.core.internetScanStatus()))) app_.relayout();
  }

  // The folder for recordings, chosen with Windows' own folder picker.
  void chooseRecordingFolder() {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg) {
      app_.announce("The folder picker couldn't open.");
      return;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Choose the folder for your recordings");
    dlg->SetOkButtonLabel(L"Choose");
    std::string current = app_.core.recordingFolder();
    wd::makeDirs(current);
    IShellItem* start = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(u16(current).c_str(), nullptr, IID_PPV_ARGS(&start))) && start) {
      dlg->SetFolder(start);
      start->Release();
    }
    std::string chosen;
    if (SUCCEEDED(dlg->Show(app_.main))) {
      IShellItem* item = nullptr;
      if (SUCCEEDED(dlg->GetResult(&item)) && item) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
          chosen = u8(path);
          CoTaskMemFree(path);
        }
        item->Release();
      }
    }
    dlg->Release();
    if (chosen.empty()) return;
    wd::Settings& s = app_.core.library().settings;
    s.recordFolder = chosen == app_.core.defaultRecordingFolder() ? std::string() : chosen;
    app_.core.library().save();
    setTextIfChanged(recFolder_, u16(app_.core.recordingFolder()));
    app_.announce("Recordings will be saved in " + app_.core.recordingFolderWords(chosen) + ".");
  }

  void fillCountries() {
    bool was = loading_;
    loading_ = true;
    const wd::Settings& s = app_.core.library().settings;
    std::string sys = wd::platformCountryCode();
    std::wstring automatic = L"Automatic";
    if (!sys.empty()) automatic += L" (from Windows: " + u16(app_.countryName(sys)) + L")";
    std::vector<std::wstring> items = {automatic};
    int sel = 0;
    for (size_t i = 0; i < app_.countries.size(); ++i) {
      items.push_back(facetText(app_.countries[i]));
      if (!s.homeCountry.empty() && wd::iequals(app_.countries[i].code, s.homeCountry)) sel = (int)i + 1;
    }
    if (!s.homeCountry.empty() && sel == 0 && app_.countries.empty()) {
      items.push_back(u16(s.homeCountry));  // the list is still loading: show the saved code
      sel = 1;
    }
    fillCombo(country_, items, sel);
    loading_ = was;
    fillStates();
  }

  void fillStates() {
    std::string code = app_.core.homeCountry();
    std::string want = app_.core.library().settings.homeState;
    int token = ++statesToken_;
    states_.clear();
    fillCombo(state_, {L"Whole country"}, 0);
    app_.withStates(code, [this, token, want](const std::vector<wd::Facet>& st) {
      if (token != statesToken_) return;
      bool was = loading_;
      loading_ = true;
      states_ = st;
      std::vector<std::wstring> items = {L"Whole country"};
      int sel = 0;
      for (size_t i = 0; i < st.size(); ++i) {
        items.push_back(facetText(st[i]));
        if (!want.empty() && wd::iequals(st[i].name, want)) sel = (int)i + 1;
      }
      fillCombo(state_, items, sel);
      loading_ = was;
    });
  }

  void fillMains() {
    bool was = loading_;
    loading_ = true;
    const wd::Settings& s = app_.core.library().settings;
    // what "automatic" means right now, from the home country
    int saved = s.mainsHz;
    app_.core.library().settings.mainsHz = 0;
    int automaticHz = app_.core.mainsHz();
    app_.core.library().settings.mainsHz = saved;
    fillCombo(mains_,
              {L"Automatic (" + std::to_wstring(automaticHz) + L" Hz here)", L"60 Hz (North America and some other places)",
               L"50 Hz (most other places)"},
              saved == 60 ? 1 : saved == 50 ? 2 : 0);
    loading_ = was;
  }

  void updateFooter() {
    std::string server = app_.core.directory().serverName();
    std::string t = "Station directory: radio-browser.info";
    if (!server.empty()) t += " (server " + server + ")";
    t += ", plus " + wd::catalogSummary() + ".";
    std::string dev = app_.core.player().outputDevice();
    int rate = app_.core.player().outputRate();
    if (!dev.empty()) t += "\nSound output: " + dev + (rate > 0 ? wd::format(", %d Hz.", rate) : std::string("."));
    t += "\nYour favorites and settings are kept in " + app_.core.library().path() + ".";
    if (setTextIfChanged(footer_, u16(t))) app_.relayout();
  }

  HWND title_ = nullptr, subtitle_ = nullptr;
  HWND secStart_ = nullptr, startLabel_ = nullptr, startup_ = nullptr;
  HWND secAnnounce_ = nullptr, titles_ = nullptr, status_ = nullptr;
  HWND secPlayback_ = nullptr, bufferLabel_ = nullptr, buffer_ = nullptr, tuning_ = nullptr, reconnect_ = nullptr,
       checkFavs_ = nullptr;
  HWND secWhere_ = nullptr, countryLabel_ = nullptr, country_ = nullptr, stateLabel_ = nullptr, state_ = nullptr,
       mainsLabel_ = nullptr, mains_ = nullptr;
  HWND secLists_ = nullptr, hideBroken_ = nullptr, playable_ = nullptr, scanInternet_ = nullptr, scanNow_ = nullptr,
       scanStatus_ = nullptr;
  unsigned ticks_ = 0;
  HWND secRecord_ = nullptr, recWhatLabel_ = nullptr, recWhat_ = nullptr, recFormatLabel_ = nullptr, recFormat_ = nullptr,
       recKbpsLabel_ = nullptr, recKbps_ = nullptr, recFolderLabel_ = nullptr, recFolder_ = nullptr,
       recChoose_ = nullptr, recOpen_ = nullptr, recKeep_ = nullptr, recSplit_ = nullptr, recHelp_ = nullptr;
  HWND secLook_ = nullptr, themeLabel_ = nullptr, theme_ = nullptr, footer_ = nullptr;
  std::vector<RECT> cards_;
  std::vector<wd::Facet> states_;
  int statesToken_ = 0;
  bool loading_ = false;
};

std::unique_ptr<Page> makeSettingsPage(App& app) { return std::unique_ptr<Page>(new SettingsPage(app)); }

}  // namespace wdw
