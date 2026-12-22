// Berry Burst Radio for Linux — Now Playing (the main screen), the player bar under the other pages, and the Type
// of radio, Brand and Model lists shared by Now Playing and the Radio Sound page.
#include <algorithm>
#include <cmath>

#include "ui.h"

namespace wdl {
namespace {

int profileIndex(const std::string& id) {
  const auto& profs = wd::radioProfiles();
  for (size_t i = 0; i < profs.size(); ++i)
    if (profs[i].id == id) return (int)i;
  return -1;
}

std::string categoryName(const std::string& id) {
  for (auto& c : wd::profileCategories())
    if (c.id == id) return c.name;
  return id;
}

// Taking the sensitivity away from the focused control would leave the keyboard nowhere: move the focus first.
void enableSafely(GtkWidget* w, bool on, GtkWidget* fallback) {
  if (!w || (gtk_widget_get_sensitive(w) != FALSE) == on) return;
  if (!on && gtk_widget_has_focus(w) && fallback && gtk_widget_get_sensitive(fallback)) gtk_widget_grab_focus(fallback);
  gtk_widget_set_sensitive(w, on);
}

std::string statusText(const wd::PlayerStatus& st) {
  switch (st.state) {
    case wd::PlayState::Stopped: return "Stopped.";
    case wd::PlayState::Playing:
      if (!st.hdLock) return "Playing.";
      break;  // an HD radio is locking on: say so
    default: break;
  }
  if (!st.message.empty()) {
    std::string m = st.message;
    if (m.back() != '.' && m.back() != '!' && m.back() != '?' && !wd::endsWith(m, "\xE2\x80\xA6") && !wd::endsWith(m, "..."))
      m += ".";
    return m;
  }
  return std::string(wd::playStateName(st.state)) + "...";
}

std::string soundDescription(App& app) {
  const auto& set = app.core.library().settings;
  const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
  if (set.bypass || !p || p->id == wd::kOriginalProfileId)
    return "Original sound: the stream exactly as the station sends it, with no radio effects.";
  std::string band = wd::bandName(p->band);
  std::string plays = "Plays: " + band;
  if (band.find("stereo") == std::string::npos && band.find("mono") == std::string::npos)
    plays += p->stereo ? ", stereo" : ", mono";
  if (p->batteryPowered) plays += ", runs on batteries";
  return p->description + " " + plays + ".";
}

// A card: a framed box with room inside, holding a section of the page.
GtkWidget* card(GtkWidget** inner) {
  GtkWidget* f = gtk_frame_new(nullptr);
  gtk_frame_set_shadow_type(GTK_FRAME(f), GTK_SHADOW_ETCHED_IN);
  GtkWidget* b = vbox(12);
  gtk_widget_set_margin_start(b, 20);
  gtk_widget_set_margin_end(b, 20);
  gtk_widget_set_margin_top(b, 18);
  gtk_widget_set_margin_bottom(b, 18);
  gtk_container_add(GTK_CONTAINER(f), b);
  gtk_widget_show(f);
  *inner = b;
  return f;
}

// A meter drawn as a picture (as on Windows), never a GtkLevelBar: screen readers take a level bar for a progress
// bar, and Linda (like NVDA) beeps at every change of one, which a level meter makes ten times a second. The
// signal is given in words by the "Signal: N of 5 bars" line instead. Colours come from the desktop theme.
struct Meter {
  double value = 0, max = 1;
  bool discrete = false;
};

gboolean drawMeter(GtkWidget* w, cairo_t* cr, gpointer) {
  auto* m = static_cast<Meter*>(g_object_get_data(G_OBJECT(w), "wd-meter"));
  if (!m) return FALSE;
  int width = gtk_widget_get_allocated_width(w), height = gtk_widget_get_allocated_height(w);
  GtkStyleContext* sc = gtk_widget_get_style_context(w);
  GdkRGBA fg;
  gtk_style_context_get_color(sc, gtk_style_context_get_state(sc), &fg);
  double frac = m->max > 0 ? std::max(0.0, std::min(1.0, m->value / m->max)) : 0;
  if (m->discrete) {
    int n = (int)m->max;
    double gap = 3, bw = (width - gap * (n - 1)) / n;
    for (int i = 0; i < n; ++i) {
      bool on = i < (int)std::lround(m->value);
      cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, on ? 0.9 : 0.2);
      cairo_rectangle(cr, i * (bw + gap), 0, bw, height);
      cairo_fill(cr);
    }
  } else {
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.2);
    cairo_rectangle(cr, 0, 0, width, height);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.9);
    cairo_rectangle(cr, 0, 0, width * frac, height);
    cairo_fill(cr);
  }
  return TRUE;
}

GtkWidget* meterBar(const std::string&, double max, bool discrete, int width) {
  GtkWidget* d = gtk_drawing_area_new();
  auto* m = new Meter{0, max, discrete};
  g_object_set_data_full(G_OBJECT(d), "wd-meter", m, [](gpointer p) { delete static_cast<Meter*>(p); });
  g_signal_connect(d, "draw", G_CALLBACK(drawMeter), nullptr);
  gtk_widget_set_can_focus(d, FALSE);
  gtk_widget_set_size_request(d, width, discrete ? 14 : 6);
  gtk_widget_set_valign(d, GTK_ALIGN_CENTER);
  // A picture with nothing to read: screen readers pass over it.
  if (AtkObject* a = gtk_widget_get_accessible(d)) atk_object_set_role(a, ATK_ROLE_REDUNDANT_OBJECT);
  gtk_widget_show(d);
  return d;
}

void setMeter(GtkWidget* w, double value) {
  auto* m = static_cast<Meter*>(g_object_get_data(G_OBJECT(w), "wd-meter"));
  if (!m || m->value == value) return;
  m->value = value;
  gtk_widget_queue_draw(w);
}

const char* kRecordHint = "Records the station you are listening to. Settings, Recording, says how.";

}  // namespace

std::string radioAnnouncement(const std::string& profileId) {
  const wd::RadioProfileInfo* p = wd::findProfile(profileId);
  if (!p || p->id == wd::kOriginalProfileId) return "Original Sound, no radio.";
  return "Radio: " + wd::radioTitle(*p) + ".";
}

// ---------------------------------------------------------------------------------------------------------
// RadioChooser

RadioChooser::RadioChooser(App& app) : app_(app) {
  type_.reset(new ListView("Type of radio", {"Type of radio"}, false));
  brand_.reset(new ListView("Brand", {"Brand"}, false));
  model_.reset(new ListView("Model", {"Model"}, false));
  box_ = hbox(16);
  gtk_box_set_homogeneous(GTK_BOX(box_), FALSE);
  struct Col {
    ListView* list;
    const char* label;
    int which;
  } cols[3] = {{type_.get(), "T_ype of radio", 0}, {brand_.get(), "_Brand", 1}, {model_.get(), "_Model", 2}};
  for (auto& c : cols) {
    c.list->setMinHeight(190);
    gtk_widget_set_size_request(c.list->widget(), 160, 190);
    GtkWidget* col = labelled(c.label, c.list->widget(), false);
    gtk_box_pack_start(GTK_BOX(box_), col, TRUE, TRUE, 0);
    int which = c.which;
    c.list->onSelect = [this, which](int row) { chosen(which, row); };
  }
  std::vector<std::vector<std::string>> rows;
  for (auto& t : wd::radioTypes()) {
    types_.push_back(t);
    rows.push_back({categoryName(t)});
  }
  type_->setRows(rows);
  sync();
}

RadioChooser::~RadioChooser() {
  if (timer_) g_source_remove(timer_);
  timer_ = 0;
}

GtkWidget* RadioChooser::firstList() const { return type_->view(); }

void RadioChooser::fillBrands(const std::string& type) {
  brandsType_ = type;
  brands_ = wd::brandsOfType(type);
  std::vector<std::vector<std::string>> rows;
  for (auto& b : brands_) rows.push_back({b});
  brand_->setRows(rows);
}

void RadioChooser::fillModels(const std::string& type, const std::string& brand) {
  modelsKey_ = type + "\x1F" + brand;
  models_ = wd::modelsOf(type, brand);
  std::vector<std::vector<std::string>> rows;
  for (size_t i : models_) rows.push_back({wd::modelLabel(wd::radioProfiles()[i])});
  model_->setRows(rows);
}

void RadioChooser::sync() {
  const auto& set = app_.core.library().settings;
  const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
  if (!p) p = wd::findProfile(wd::kOriginalProfileId);
  if (!p) return;
  std::string type = p->categoryId, brand = wd::brandLabel(*p);
  // Rows are shown as chosen without acting on them; a list already showing the row is left alone.
  auto show = [](ListView& l, int row) {
    if (row >= 0 && l.selected() != row) l.select(row, true);
  };
  auto t = std::find(types_.begin(), types_.end(), type);
  show(*type_, t != types_.end() ? (int)(t - types_.begin()) : -1);
  if (type != brandsType_) fillBrands(type);
  auto b = std::find(brands_.begin(), brands_.end(), brand);
  show(*brand_, b != brands_.end() ? (int)(b - brands_.begin()) : -1);
  if (type + "\x1F" + brand != modelsKey_) fillModels(type, brand);
  int pi = profileIndex(p->id);
  auto m = std::find(models_.begin(), models_.end(), (size_t)pi);
  show(*model_, pi >= 0 && m != models_.end() ? (int)(m - models_.begin()) : -1);
}

void RadioChooser::chosen(int which, int row) {
  if (row < 0) return;
  wd::AppCore& core = app_.core;
  const auto& set = core.library().settings;
  std::string before = set.profileId;
  bool wasOriginal = set.bypass;
  size_t r = (size_t)row;
  if (which == 2) {
    if (r >= models_.size()) return;
    const wd::RadioProfileInfo& prof = wd::radioProfiles()[models_[r]];
    if (prof.id == before && !wasOriginal) return;  // already playing (the list only took the focus)
    core.selectProfile(prof.id);
    // the screen reader reads the model itself
    if (wasOriginal && prof.id != wd::kOriginalProfileId) app_.announce("Original Sound is off.");
  } else {
    std::string pid;
    if (which == 0) {
      if (r >= types_.size()) return;
      const wd::RadioProfileInfo* cur = wd::findProfile(before);
      if (cur && cur->categoryId == types_[r] && !wasOriginal) return;
      pid = core.selectCategory(types_[r]);
    } else {
      if (r >= brands_.size()) return;
      const wd::RadioProfileInfo* cur = wd::findProfile(before);
      if (cur && cur->categoryId == brandsType_ && wd::brandLabel(*cur) == brands_[r] && !wasOriginal) return;
      pid = core.selectBrand(brandsType_, brands_[r]);
    }
    // Once arrowing pauses (the screen reader has read the new type or brand), say which radio plays now.
    if (!pid.empty() && (pid != before || wasOriginal)) scheduleAnnouncement();
  }
  sync();
}

void RadioChooser::scheduleAnnouncement() {
  if (timer_) g_source_remove(timer_);
  timer_ = g_timeout_add(700, &RadioChooser::announceLater, this);
}

gboolean RadioChooser::announceLater(gpointer self) {
  auto* c = static_cast<RadioChooser*>(self);
  c->timer_ = 0;
  c->app_.announce(radioAnnouncement(c->app_.core.library().settings.profileId));
  return G_SOURCE_REMOVE;
}

// ---------------------------------------------------------------------------------------------------------
// Now Playing

class NowPlayingPage : public Page {
 public:
  explicit NowPlayingPage(App& a) : Page(a, "now") {}
  ~NowPlayingPage() override {
    if (meterTimer_) g_source_remove(meterTimer_);
  }

  void build() override {
    add(makeHeading("Now Playing", "wd-title", 1));

    // Resume card: shown while nothing plays.
    GtkWidget* in = nullptr;
    resumeCard_ = card(&in);
    resumeText_ = makeLabel("", "wd-section");
    gtk_box_pack_start(GTK_BOX(in), resumeText_, FALSE, FALSE, 0);
    GtkWidget* row = hbox(8);
    resumeBtn_ = makeButton("Resume", [this] {
      if (hasLast_) app_.core.resumeLast();
      else app_.showPageById("popular", true);
    });
    resumeA_ = makeButton("Favorites", [this] { app_.showPageById(hasLast_ ? "favorites" : "near", true); });
    resumeB_ = makeButton("Search", [this] { app_.showPageById("search", true); });
    for (GtkWidget* b : {resumeBtn_, resumeA_, resumeB_}) gtk_box_pack_start(GTK_BOX(row), b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(in), row, FALSE, FALSE, 0);
    add(resumeCard_);

    // Station card: logo, name, song, where, quality, status; transport; record.
    GtkWidget* sc = card(&in);
    GtkWidget* top = hbox(20);
    logo_ = gtk_image_new();
    gtk_widget_set_size_request(logo_, 96, 96);
    gtk_widget_set_valign(logo_, GTK_ALIGN_START);
    gtk_widget_set_can_focus(logo_, FALSE);
    setAccName(logo_, "Station logo");
    gtk_widget_show(logo_);
    gtk_box_pack_start(GTK_BOX(top), logo_, FALSE, FALSE, 0);
    GtkWidget* text = vbox(4);
    name_ = makeLabel("", "wd-station");
    song_ = makeLabel("");
    where_ = makeLabel("", "dim-label");
    quality_ = makeLabel("", "dim-label");
    status_ = makeLabel("", "wd-bold");
    for (GtkWidget* w : {name_, song_, where_, quality_, status_}) gtk_box_pack_start(GTK_BOX(text), w, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), text, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(in), top, FALSE, FALSE, 0);

    GtkWidget* transport = hbox(8);
    prevBtn_ = makeButton("Previous", [this] { app_.core.nextFavorite(-1); });
    playBtn_ = makeButton("Play", [this] { app_.core.togglePlay(); after(); });
    stopBtn_ = makeButton("Stop", [this] {
      app_.core.stop();
      app_.announce("Stopped.");
      after();
    });
    nextBtn_ = makeButton("Next", [this] { app_.core.nextFavorite(1); });
    favBtn_ = makeButton("Add to Favorites", [this] { app_.core.toggleFavoriteCurrent(); after(); });
    setAccName(prevBtn_, "Previous favorite");
    setAccName(nextBtn_, "Next favorite");
    for (GtkWidget* b : {prevBtn_, playBtn_, stopBtn_, nextBtn_, favBtn_}) gtk_box_pack_start(GTK_BOX(transport), b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(in), transport, FALSE, FALSE, 0);

    GtkWidget* rec = hbox(12);
    recBtn_ = makeButton("Record", [this] { app_.core.toggleRecording(); after(); });
    recStatus_ = makeLabel(kRecordHint, "dim-label");
    gtk_widget_set_valign(recStatus_, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(rec), recBtn_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(rec), recStatus_, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(in), rec, FALSE, FALSE, 0);
    add(sc);

    // Sound card: volume and mute, the three radio lists, Original Sound, signal strength, description, meters.
    GtkWidget* snd = card(&in);
    GtkWidget* vol = hbox(16);
    volume_ = makeSlider("Volume", 0, 100, 1, [this](double v) { app_.core.setVolume((float)(v / 100.0)); });
    gtk_box_pack_start(GTK_BOX(vol), labelled("_Volume", volume_), FALSE, FALSE, 0);
    mute_ = makeCheck("Mute", false, [this](bool on) {
      if (on != app_.core.library().settings.muted) app_.core.toggleMute();
    });
    gtk_widget_set_valign(mute_, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(vol), mute_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(in), vol, FALSE, FALSE, 0);

    chooser_.reset(new RadioChooser(app_));
    gtk_box_pack_start(GTK_BOX(in), chooser_->widget(), FALSE, FALSE, 0);

    original_ = makeCheck("Original Sound", false, [this](bool on) {
      if (on != app_.core.library().settings.bypass) app_.core.toggleOriginalSound();
      onSoundChanged();
    });
    gtk_box_pack_start(GTK_BOX(in), original_, FALSE, FALSE, 0);

    GtkWidget* str = hbox(16);
    strength_ = makeSlider("Signal strength, weak to strong", 0, 100, 1, [this](double v) {
      wd::Adjustments a = app_.core.adjustments();
      if (std::fabs(a.reception - v / 100.0) > 0.001) {
        a.reception = (float)(v / 100.0);
        app_.core.setAdjustments(a);
      }
      setLabelText(strengthHint_, wd::signalStrengthWords(v));
    });
    GtkWidget* strL = labelled("Si_gnal strength", strength_);
    setAccName(strength_, "Signal strength, weak to strong");
    gtk_box_pack_start(GTK_BOX(str), strL, FALSE, FALSE, 0);
    strengthHint_ = makeLabel("", "dim-label", false);
    gtk_widget_set_valign(strengthHint_, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(str), strengthHint_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(in), str, FALSE, FALSE, 0);

    desc_ = makeLabel("");
    gtk_box_pack_start(GTK_BOX(in), desc_, FALSE, FALSE, 0);

    GtkWidget* meters = hbox(16);
    meters_ = meters;
    signal_ = makeLabel("Signal: none", nullptr, false);
    signalBar_ = meterBar("Signal bars", 5, true, 60);
    levelL_ = meterBar("Left channel level", 1, false, 180);
    levelR_ = meterBar("Right channel level", 1, false, 180);
    GtkWidget* levels = vbox(2);
    gtk_widget_set_valign(levels, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(levels), levelL_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(levels), levelR_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meters), signal_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meters), signalBar_, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meters), levels, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(in), meters, FALSE, FALSE, 0);
    add(snd);

    onLogoChanged();
    onSoundChanged();
    refresh(app_.core.player().status(), true);
  }

  GtkWidget* firstFocus() override { return resumeVisible_ ? resumeBtn_ : playBtn_; }

  void onShow() override {
    applyMeterSetting();
    refresh(app_.core.player().status(), true);
  }

  // Settings, "Show sound meters": when off, the meters and the signal line are gone from the page (not just
  // hidden from screen readers) and nothing measures or updates them.
  void applyMeterSetting() {
    bool on = app_.core.library().settings.showMeters;
    showWidget(meters_, on);
    if (on && !meterTimer_) {
      signalShown_ = false;
      meterTimer_ = g_timeout_add(100, &NowPlayingPage::meterCb, this);
    } else if (!on && meterTimer_) {
      g_source_remove(meterTimer_);
      meterTimer_ = 0;
    }
  }
  void onHide() override {
    if (meterTimer_) g_source_remove(meterTimer_);
    meterTimer_ = 0;
  }

  void onTick(const wd::PlayerStatus& st) override { refresh(st, false); }
  void onLibraryChanged() override { refresh(app_.core.player().status(), false); }

  void onLogoChanged() override {
    if (!logo_) return;
    if (app_.logo)
      gtk_image_set_from_pixbuf(GTK_IMAGE(logo_), app_.logo);
    else {
      gtk_image_set_from_icon_name(GTK_IMAGE(logo_), "audio-x-generic", GTK_ICON_SIZE_DIALOG);
      gtk_image_set_pixel_size(GTK_IMAGE(logo_), 96);
    }
  }

  void onSoundChanged() override {
    if (!volume_) return;
    const auto& set = app_.core.library().settings;
    setSliderSilently(volume_, std::lround(set.volume * 100));
    setCheckSilently(mute_, set.muted);
    setCheckSilently(original_, set.bypass);
    chooser_->sync();
    bool radioOn = !set.bypass && set.profileId != wd::kOriginalProfileId;
    int sv = (int)std::lround(app_.core.adjustments().reception * 100);
    setSliderSilently(strength_, sv);
    setLabelText(strengthHint_, radioOn ? wd::signalStrengthWords(sv) : std::string());
    enableSafely(strength_, radioOn, original_);
    setLabelText(desc_, soundDescription(app_));
  }

 private:
  void after() { refresh(app_.core.player().status(), false); }

  void refresh(const wd::PlayerStatus& st, bool force) {
    if (!name_) return;
    wd::AppCore& core = app_.core;
    bool active = core.player().active();

    hasLast_ = core.canResume();
    if (hasLast_) {
      wd::Station last = core.library().lastStation();
      setLabelText(resumeText_, "Pick up where you left off.");
      setButtonTitle(resumeBtn_, "Resume " + core.library().displayName(last));
      setButtonTitle(resumeA_, "Favorites");
    } else {
      setLabelText(resumeText_, std::string("Welcome to ") + wd::kAppName + ". Choose a station to start.");
      setButtonTitle(resumeBtn_, "Popular Worldwide");
      setButtonTitle(resumeA_, "Near Me");
    }
    bool wantResume = !active;
    if (wantResume != resumeVisible_ || force) {
      bool focusInCard = app_.focusIsIn(resumeCard_);
      resumeVisible_ = wantResume;
      if (!wantResume && focusInCard) gtk_widget_grab_focus(playBtn_);
      showWidget(resumeCard_, wantResume);
    }

    wd::Station cur = st.station.empty() ? core.currentStation() : st.station;
    setLabelText(name_, cur.empty() ? "No station chosen yet" : core.library().displayName(cur));
    std::string song;
    if (st.state != wd::PlayState::Stopped && !st.title.empty()) song = "Now playing: " + st.title;
    setLabelText(song_, song);
    showWidget(song_, !song.empty());
    std::string where = cur.location();
    std::string genre = cur.genre();
    if (!genre.empty()) where += (where.empty() ? "" : " \xC2\xB7 ") + genre;
    setLabelText(where_, where);
    std::string q = (st.state != wd::PlayState::Stopped && !st.streamInfo.empty()) ? st.streamInfo : cur.quality();
    std::string hd = cur.hdChannel();
    if (!hd.empty() && q.find(hd) == std::string::npos) q = q.empty() ? hd : hd + " \xC2\xB7 " + q;
    setLabelText(quality_, q);
    setLabelText(status_, cur.empty() && st.state == wd::PlayState::Stopped ? "" : statusText(st));
    setButtonTitle(playBtn_, active ? "Pause" : "Play");
    bool fav = !cur.empty() && core.library().isFavorite(cur);
    setButtonTitle(favBtn_, fav ? "Remove from Favorites" : "Add to Favorites");
    enableSafely(favBtn_, !cur.empty(), playBtn_);
    enableSafely(stopBtn_, active, playBtn_);
    bool recording = core.isRecording();
    setButtonTitle(recBtn_, recording ? "Stop Recording" : "Record");
    setLabelText(recStatus_, recording ? core.recordingStatusText() : std::string(kRecordHint));
    bool haveFavs = !core.library().favorites.empty();
    enableSafely(prevBtn_, haveFavs, playBtn_);
    enableSafely(nextBtn_, haveFavs, playBtn_);
  }

  static gboolean meterCb(gpointer self) {
    static_cast<NowPlayingPage*>(self)->meters(g_app->core.player().status());
    return G_SOURCE_CONTINUE;
  }

  void meters(const wd::PlayerStatus& st) {
    bool playing = st.state == wd::PlayState::Playing;
    int bars = playing ? std::max(0, std::min(5, (int)std::lround(st.signal * 5))) : 0;
    if (bars != bars_ || !signalShown_) {
      bars_ = bars;
      signalShown_ = true;
      setLabelText(signal_, playing ? "Signal: " + std::to_string(bars) + " of 5 bars" : "Signal: none");
      setMeter(signalBar_, bars);
    }
    float l = playing ? st.levelL : 0, r = playing ? st.levelR : 0;
    float nl = std::max(l, lvL_ * 0.8f), nr = std::max(r, lvR_ * 0.8f);
    if (std::fabs(nl - lvL_) > 0.004f || std::fabs(nr - lvR_) > 0.004f) {
      lvL_ = nl < 0.004f ? 0 : std::min(1.0f, nl);
      lvR_ = nr < 0.004f ? 0 : std::min(1.0f, nr);
      setMeter(levelL_, lvL_);
      setMeter(levelR_, lvR_);
    }
  }

  GtkWidget *resumeCard_ = nullptr, *resumeText_ = nullptr, *resumeBtn_ = nullptr, *resumeA_ = nullptr,
            *resumeB_ = nullptr;
  GtkWidget *logo_ = nullptr, *name_ = nullptr, *song_ = nullptr, *where_ = nullptr, *quality_ = nullptr,
            *status_ = nullptr;
  GtkWidget *prevBtn_ = nullptr, *playBtn_ = nullptr, *stopBtn_ = nullptr, *nextBtn_ = nullptr, *favBtn_ = nullptr;
  GtkWidget *recBtn_ = nullptr, *recStatus_ = nullptr;
  GtkWidget *volume_ = nullptr, *mute_ = nullptr, *original_ = nullptr, *strength_ = nullptr, *strengthHint_ = nullptr,
            *desc_ = nullptr;
  GtkWidget* meters_ = nullptr;
  GtkWidget *signal_ = nullptr, *signalBar_ = nullptr, *levelL_ = nullptr, *levelR_ = nullptr;
  std::unique_ptr<RadioChooser> chooser_;
  bool resumeVisible_ = false, hasLast_ = false, signalShown_ = false;
  int bars_ = 0;
  float lvL_ = 0, lvR_ = 0;
  guint meterTimer_ = 0;
};

// ---------------------------------------------------------------------------------------------------------
// Player bar (under every page except Now Playing)

class PlayerBar : public Page {
 public:
  explicit PlayerBar(App& a) : Page(a, "bar") {}
  bool scrolls() const override { return false; }

  void build() override {
    gtk_widget_set_margin_start(box_, 16);
    gtk_widget_set_margin_end(box_, 16);
    gtk_widget_set_margin_top(box_, 8);
    gtk_widget_set_margin_bottom(box_, 10);
    gtk_box_set_spacing(GTK_BOX(box_), 6);
    text_ = makeLabel("", "wd-bold", false);
    gtk_label_set_ellipsize(GTK_LABEL(text_), PANGO_ELLIPSIZE_END);
    add(text_);
    GtkWidget* row = hbox(8);
    prevBtn_ = makeButton("Previous", [this] { app_.core.nextFavorite(-1); });
    playBtn_ = makeButton("Play", [this] { app_.core.togglePlay(); after(); });
    stopBtn_ = makeButton("Stop", [this] {
      app_.core.stop();
      app_.announce("Stopped.");
      after();
    });
    nextBtn_ = makeButton("Next", [this] { app_.core.nextFavorite(1); });
    setAccName(prevBtn_, "Previous favorite");
    setAccName(nextBtn_, "Next favorite");
    for (GtkWidget* b : {prevBtn_, playBtn_, stopBtn_, nextBtn_}) gtk_box_pack_start(GTK_BOX(row), b, FALSE, FALSE, 0);
    fav_ = makeCheck("Favorite", false, [this](bool) {
      app_.core.toggleFavoriteCurrent();
      after();
    });
    setAccName(fav_, "Favorite (the playing station)");
    gtk_widget_set_margin_start(fav_, 8);
    gtk_widget_set_valign(fav_, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(row), fav_, FALSE, FALSE, 0);
    volume_ = makeSlider("Volume", 0, 100, 1, [this](double v) { app_.core.setVolume((float)(v / 100.0)); });
    gtk_widget_set_size_request(volume_, 170, -1);
    gtk_box_pack_end(GTK_BOX(row), labelled("Volume", volume_), FALSE, FALSE, 0);
    add(row);
    onSoundChanged();
    onTick(app_.core.player().status());
  }

  void onSoundChanged() override {
    if (volume_) setSliderSilently(volume_, std::lround(app_.core.library().settings.volume * 100));
  }

  void onLibraryChanged() override { onTick(app_.core.player().status()); }

  void onTick(const wd::PlayerStatus& st) override {
    if (!text_) return;
    wd::AppCore& core = app_.core;
    bool active = core.player().active();
    wd::Station cur = st.station.empty() ? core.currentStation() : st.station;
    std::string t;
    if (cur.empty()) {
      t = "Nothing is playing.";
    } else {
      t = core.library().displayName(cur);
      if (st.state != wd::PlayState::Stopped && !st.title.empty()) t += "  \xE2\x80\x94  " + st.title;
      else if (st.state != wd::PlayState::Playing) t += "  \xE2\x80\x94  " + statusText(st);
    }
    setLabelText(text_, t);
    setButtonTitle(playBtn_, active ? "Pause" : "Play");
    bool fav = !cur.empty() && core.library().isFavorite(cur);
    setCheckSilently(fav_, fav);
    enableSafely(fav_, !cur.empty(), playBtn_);
    enableSafely(stopBtn_, active, playBtn_);
    bool haveFavs = !core.library().favorites.empty();
    enableSafely(prevBtn_, haveFavs, playBtn_);
    enableSafely(nextBtn_, haveFavs, playBtn_);
  }

 private:
  void after() { onTick(app_.core.player().status()); }
  GtkWidget *text_ = nullptr, *prevBtn_ = nullptr, *playBtn_ = nullptr, *stopBtn_ = nullptr, *nextBtn_ = nullptr,
            *fav_ = nullptr, *volume_ = nullptr;
};

std::unique_ptr<Page> makeNowPlayingPage(App& app) { return std::unique_ptr<Page>(new NowPlayingPage(app)); }
std::unique_ptr<Page> makePlayerBar(App& app) { return std::unique_ptr<Page>(new PlayerBar(app)); }

}  // namespace wdl
