// Berry Burst Radio for Linux — the Settings page. Every change is saved at once. (No Theme setting: the Linux
// version follows the desktop's own theme, high contrast and large text included.)
#include <algorithm>
#include <cstdlib>

#include "catalog.h"
#include "platform.h"
#include "recorder.h"
#include "ui.h"

namespace wdl {
namespace {

const int kBufferMs[] = {1500, 3000, 8000, 15000};

}  // namespace

class SettingsPage : public Page {
 public:
  explicit SettingsPage(App& a) : Page(a, "settings") {}

  void build() override {
    std::string app = wd::kAppName;
    addTitle("Settings", "Changes are saved as you make them.");

    section("Starting up");
    startup_ = makeCombo("When " + app + " opens", [this](int i) {
      S().startup = i == 1 ? wd::Settings::AutoResume : wd::Settings::ShowResume;
      save();
    });
    fillComboSilently(startup_, {"Show Now Playing with a Resume button", "Resume the last station automatically"}, 0);
    add(labelled("_When " + app + " opens", startup_));

    section("Announcements");
    titles_ = check("Announce song and show titles", [this](bool on) { S().announceTitles = on; });
    status_ = check("Announce connection changes", [this](bool on) { S().announceStatus = on; });
    speak_ = check("Also speak announcements with Speech Dispatcher", [this](bool on) { S().speakAloud = on; });
    add(makeLabel("For use without a screen reader. Linda and Orca already read announcements.", "dim-label"));

    section("Now Playing");
    meters_ = check("Show sound meters", [this](bool on) { S().showMeters = on; });
    add(makeLabel("The signal bars, the signal line and the left and right sound levels on Now Playing. Turn this "
                  "off to remove them completely.", "dim-label"));

    section("Playback");
    buffer_ = makeCombo("Buffer", [this](int i) {
      S().bufferMs = kBufferMs[std::max(0, std::min(3, i))];
      save();
    });
    fillComboSilently(buffer_, {"Short (1.5 seconds)", "Normal (3 seconds)", "Long (8 seconds)", "Very long (15 seconds)"}, 1);
    add(labelled("_Buffer", buffer_));
    tuning_ = check("Tuning sounds between stations", [this](bool on) { S().tuningSounds = on; });
    reconnect_ = check("Reconnect automatically and follow stations that move or are taken over",
                       [this](bool on) { S().autoReconnect = on; });
    checkFavs_ = check("Check favorites for moved stations when " + app + " opens",
                       [this](bool on) { S().checkFavoritesAtStart = on; });

    section("Recording");
    std::vector<std::string> whats, formats, kbps;
    for (int w = 0; w < 3; ++w) whats.push_back(wd::recordWhatTitle((wd::RecordWhat)w));
    for (int f = 0; f < 3; ++f) formats.push_back(wd::recordFormatTitle((wd::RecordFormat)f));
    for (int k : wd::kAacKbps)
      kbps.push_back(std::to_string(k) + " kbps" + (k == 96 ? " (smallest files)" : k == 192 ? " (best)" : ""));
    recWhat_ = makeCombo("Record", [this](int i) {
      S().recordWhat = std::max(0, std::min(2, i));
      save();
    });
    fillComboSilently(recWhat_, whats, 0);
    add(labelled("_Record", recWhat_));
    recFormat_ = makeCombo("Format", [this](int i) {
      S().recordFormat = std::max(0, std::min(2, i));
      save();
    });
    fillComboSilently(recFormat_, formats, 0);
    add(labelled("_Format", recFormat_));
    recKbps_ = makeCombo("AAC quality", [this](int i) {
      S().recordKbps = wd::kAacKbps[std::max(0, std::min(3, i))];
      save();
    });
    fillComboSilently(recKbps_, kbps, 3);
    add(labelled("AAC _quality", recKbps_));
    recFolder_ = makeLabel("");
    gtk_label_set_selectable(GTK_LABEL(recFolder_), TRUE);
    GtkWidget* folderRow = hbox(12);
    gtk_box_pack_start(GTK_BOX(folderRow), makeLabel("Save recordings in:", nullptr, false), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(folderRow), recFolder_, TRUE, TRUE, 0);
    add(folderRow);
    GtkWidget* buttons = hbox(12);
    recChoose_ = makeButton("Choose Folder...", [this] { chooseRecordingFolder(); });
    setAccDescription(recChoose_, "Choose the folder for your recordings");
    recOpen_ = makeButton("Open Recordings Folder", [this] { app_.core.openRecordingsFolder(); });
    gtk_box_pack_start(GTK_BOX(buttons), recChoose_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(buttons), recOpen_, FALSE, FALSE, 0);
    add(buttons);
    recKeep_ = check("When I change stations, go on recording the new station in a new file",
                     [this](bool on) { S().recordKeepGoing = on; });
    recSplit_ = check("Split recordings by song", [this](bool on) { S().recordSplitBySong = on; });
    add(makeLabel("Press Record on Now Playing (Ctrl+R) to start and stop. The station's stream exactly as sent is "
                  "saved without any conversion, so Format and AAC quality don't apply to it. Split recordings by song "
                  "saves each song in its own file, named after the song, in a folder for that recording; it goes by "
                  "the song titles the station sends. Record only what you have the right to record.",
                  "dim-label"));

    section("Where you are");
    country_ = makeCombo("Country", [this](int i) {
      std::string code;
      if (i > 0 && (size_t)(i - 1) < app_.countries.size()) code = app_.countries[(size_t)(i - 1)].code;
      else if (i > 0) code = S().homeCountry;  // the saved country, shown on its own while the list loads
      if (code == S().homeCountry) return;
      S().homeCountry = code;
      S().homeState.clear();
      save();
      fillStates();
      fillMains();
    });
    add(labelled("_Country", country_));
    state_ = makeCombo("State or region", [this](int i) {
      S().homeState = (i > 0 && (size_t)(i - 1) < states_.size()) ? states_[(size_t)(i - 1)].name : "";
      save();
    });
    add(labelled("_State or region", state_));
    mains_ = makeCombo("Mains power hum", [this](int i) {
      S().mainsHz = i == 1 ? 60 : i == 2 ? 50 : 0;
      save();
    });
    add(labelled("_Mains power hum", mains_));

    section("Station lists");
    hideBroken_ = check("Hide stations that fail the directory's checks", [this](bool on) { S().hideBroken = on; });
    playable_ = check("Only show stations " + app + " can play", [this](bool on) { S().playableOnly = on; });
    scanInternet_ = check("Scan internet-only stations once a day: add new ones and follow moved streams",
                          [this](bool on) { S().scanInternetStreams = on; });
    scanNow_ = makeButton("Scan Internet Streams Now", [this] {
      app_.core.startInternetScan(true);
      showScanStatus();
    });
    add(scanNow_);
    scanStatus_ = makeLabel("", "dim-label");
    add(scanStatus_);

    footer_ = makeLabel("", "dim-label");
    gtk_label_set_selectable(GTK_LABEL(footer_), TRUE);
    gtk_widget_set_margin_top(footer_, 12);
    add(footer_);
    load();
  }

  GtkWidget* firstFocus() override { return startup_; }

  void onTick(const wd::PlayerStatus&) override {
    if (++ticks_ % 8 == 0) showScanStatus();  // every two seconds or so
  }

  void onShow() override {
    load();
    app_.withCountries([this] { fillCountries(); });
  }

 private:
  wd::Settings& S() { return app_.core.library().settings; }

  void section(const std::string& title) {
    GtkWidget* h = makeHeading(title, "wd-section", 2);
    gtk_widget_set_margin_top(h, 12);
    add(h);
  }

  // A check box whose change is saved at once.
  GtkWidget* check(const std::string& title, std::function<void(bool)> set) {
    GtkWidget* c = makeCheck(title, false, [this, set](bool on) {
      set(on);
      save();
    });
    add(c);
    return c;
  }

  void save() {
    app_.core.applySettings();
    app_.core.library().save();
  }

  // Puts the saved settings into the controls (silently: nothing is acted on).
  void load() {
    const wd::Settings& s = app_.core.library().settings;
    setComboSilently(startup_, s.startup == wd::Settings::AutoResume ? 1 : 0);
    setCheckSilently(titles_, s.announceTitles);
    setCheckSilently(status_, s.announceStatus);
    setCheckSilently(speak_, s.speakAloud);
    setCheckSilently(meters_, s.showMeters);
    setCheckSilently(tuning_, s.tuningSounds);
    setCheckSilently(reconnect_, s.autoReconnect);
    setCheckSilently(checkFavs_, s.checkFavoritesAtStart);
    setCheckSilently(hideBroken_, s.hideBroken);
    setCheckSilently(playable_, s.playableOnly);
    int b = 0;
    for (int i = 0; i < 4; ++i)
      if (std::abs(kBufferMs[i] - s.bufferMs) < std::abs(kBufferMs[b] - s.bufferMs)) b = i;
    setComboSilently(buffer_, b);
    setComboSilently(recWhat_, std::max(0, std::min(2, s.recordWhat)));
    setComboSilently(recFormat_, std::max(0, std::min(2, s.recordFormat)));
    int k = 3;
    for (int i = 0; i < 4; ++i)
      if (wd::kAacKbps[i] == s.recordKbps) k = i;
    setComboSilently(recKbps_, k);
    setCheckSilently(recKeep_, s.recordKeepGoing);
    setCheckSilently(recSplit_, s.recordSplitBySong);
    setCheckSilently(scanInternet_, s.scanInternetStreams);
    showScanStatus();
    setLabelText(recFolder_, app_.core.recordingFolder());
    fillCountries();
    fillMains();
    updateFooter();
  }

  void showScanStatus() { setLabelText(scanStatus_, app_.core.internetScanStatus()); }

  void chooseRecordingFolder() {
    std::string current = app_.core.recordingFolder();
    wd::makeDirs(current);
    std::string chosen;
    if (!chooseFolder(app_, "Choose the folder for your recordings", current, chosen) || chosen.empty()) return;
    wd::Settings& s = app_.core.library().settings;
    s.recordFolder = chosen == app_.core.defaultRecordingFolder() ? std::string() : chosen;
    app_.core.library().save();
    setLabelText(recFolder_, app_.core.recordingFolder());
    app_.announce("Recordings will be saved in " + app_.core.recordingFolderWords(chosen) + ".");
  }

  void fillCountries() {
    const wd::Settings& s = app_.core.library().settings;
    std::string sys = wd::platformCountryCode();
    std::string automatic = "Automatic";
    if (!sys.empty()) automatic += " (from the system: " + app_.countryName(sys) + ")";
    std::vector<std::string> items = {automatic};
    int sel = 0;
    for (size_t i = 0; i < app_.countries.size(); ++i) {
      items.push_back(facetText(app_.countries[i]));
      if (!s.homeCountry.empty() && wd::iequals(app_.countries[i].code, s.homeCountry)) sel = (int)i + 1;
    }
    if (!s.homeCountry.empty() && sel == 0 && app_.countries.empty()) {
      items.push_back(s.homeCountry);  // the list is still loading: show the saved code
      sel = 1;
    }
    fillComboSilently(country_, items, sel);
    fillStates();
  }

  void fillStates() {
    std::string code = app_.core.homeCountry();
    std::string want = app_.core.library().settings.homeState;
    int token = ++statesToken_;
    states_.clear();
    fillComboSilently(state_, {"Whole country"}, 0);
    app_.withStates(code, [this, token, want](const std::vector<wd::Facet>& st) {
      if (token != statesToken_) return;
      states_ = st;
      std::vector<std::string> items = {"Whole country"};
      int sel = 0;
      for (size_t i = 0; i < st.size(); ++i) {
        items.push_back(facetText(st[i]));
        if (!want.empty() && wd::iequals(st[i].name, want)) sel = (int)i + 1;
      }
      fillComboSilently(state_, items, sel);
    });
  }

  void fillMains() {
    wd::Settings& s = app_.core.library().settings;
    // what "automatic" means right now, from the home country
    int saved = s.mainsHz;
    s.mainsHz = 0;
    int automaticHz = app_.core.mainsHz();
    s.mainsHz = saved;
    fillComboSilently(mains_,
                      {"Automatic (" + std::to_string(automaticHz) + " Hz here)",
                       "60 Hz (North America and some other places)", "50 Hz (most other places)"},
                      saved == 60 ? 1 : saved == 50 ? 2 : 0);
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
    setLabelText(footer_, t);
  }

  GtkWidget *startup_ = nullptr, *titles_ = nullptr, *status_ = nullptr, *speak_ = nullptr, *meters_ = nullptr;
  GtkWidget *buffer_ = nullptr, *tuning_ = nullptr, *reconnect_ = nullptr, *checkFavs_ = nullptr;
  GtkWidget *recWhat_ = nullptr, *recFormat_ = nullptr, *recKbps_ = nullptr, *recFolder_ = nullptr,
            *recChoose_ = nullptr, *recOpen_ = nullptr, *recKeep_ = nullptr, *recSplit_ = nullptr;
  GtkWidget *country_ = nullptr, *state_ = nullptr, *mains_ = nullptr;
  GtkWidget *hideBroken_ = nullptr, *playable_ = nullptr, *scanInternet_ = nullptr, *scanNow_ = nullptr,
            *scanStatus_ = nullptr, *footer_ = nullptr;
  std::vector<wd::Facet> states_;
  int statesToken_ = 0;
  unsigned ticks_ = 0;
};

std::unique_ptr<Page> makeSettingsPage(App& app) { return std::unique_ptr<Page>(new SettingsPage(app)); }

}  // namespace wdl
