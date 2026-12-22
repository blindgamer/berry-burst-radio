// Berry Burst Radio for Linux — the Radio Sound page: choose a type of radio, a brand and a model, hear it live,
// and adjust its knobs (remembered per radio).
#include <algorithm>
#include <cctype>
#include <cmath>

#include "ui.h"

namespace wdl {
namespace {

struct KnobInfo {
  const char* name;
  const char* low;
  const char* high;
  int lo, hi;
};

const KnobInfo kKnobs[] = {
    {"Signal strength", "Weak", "Strong", 0, 100},
    {"Tone", "Dark", "Bright", -100, 100},
    {"Bass", "Less", "More", -100, 100},
    {"Static", "Less", "More", -100, 100},
    {"Drive", "Clean", "Overdriven", -100, 100},
};
constexpr int kKnobCount = 5;

std::string lower(const char* s) {
  std::string w = s;
  for (auto& c : w) c = (char)tolower((unsigned char)c);
  return w;
}

}  // namespace

class SoundPage : public Page {
 public:
  explicit SoundPage(App& a) : Page(a, "sound") {}

  void build() override {
    addTitle("Radio Sound",
             "Make any station sound like a real radio. Choose a type of radio, a brand and a model: the station plays "
             "through that radio the moment you choose, so you can arrow through them and listen.");
    chooser_.reset(new RadioChooser(app_));
    add(chooser_->widget());
    original_ = makeCheck("Original Sound (no radio effects)", false, [this](bool) {
      app_.core.toggleOriginalSound();
      syncFromCore();
    });
    add(original_);

    // The chosen radio
    radioName_ = makeHeading("", "wd-section", 2);
    add(radioName_);
    desc_ = makeLabel("");
    add(desc_);
    plays_ = makeLabel("", "dim-label");
    add(plays_);

    // Knobs
    add(makeHeading("Adjust this radio", "wd-section", 2));
    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_widget_show(grid);
    for (int i = 0; i < kKnobCount; ++i) {
      const KnobInfo& k = kKnobs[i];
      GtkWidget* name = makeLabel(k.name, nullptr, false);
      GtkWidget* low = makeLabel(k.low, "dim-label", false);
      gtk_label_set_xalign(GTK_LABEL(low), 1.0f);
      knob_[i] = makeSlider(std::string(k.name) + ", " + lower(k.low) + " to " + lower(k.high), k.lo, k.hi, 1,
                            [this](double) { applyKnobs(); });
      gtk_scale_set_draw_value(GTK_SCALE(knob_[i]), FALSE);
      GtkWidget* high = makeLabel(k.high, "dim-label", false);
      gtk_grid_attach(GTK_GRID(grid), name, 0, i, 1, 1);
      gtk_grid_attach(GTK_GRID(grid), low, 1, i, 1, 1);
      gtk_grid_attach(GTK_GRID(grid), knob_[i], 2, i, 1, 1);
      gtk_grid_attach(GTK_GRID(grid), high, 3, i, 1, 1);
    }
    add(grid);
    room_ = makeCombo("Room", [this](int) { applyKnobs(); });
    add(labelled("_Room", room_));
    battery_ = makeCombo("Battery", [this](int) { applyKnobs(); });
    fillComboSilently(battery_, {"Fresh batteries", "Low batteries", "Nearly dead batteries"}, 0);
    add(labelled("_Battery", battery_));
    resetBtn_ = makeButton("Reset to Factory Sound", [this] {
      app_.core.resetAdjustments();
      app_.announce("The radio sound is back to how it was sold.");
      syncFromCore();
    });
    add(resetBtn_);
    syncFromCore();
  }

  GtkWidget* firstFocus() override { return chooser_ ? chooser_->firstList() : nullptr; }
  void onShow() override { syncFromCore(); }
  void onSoundChanged() override { syncFromCore(); }

 private:
  void applyKnobs() {
    if (syncing_) return;
    wd::Adjustments a = app_.core.adjustments();
    auto pos = [&](int i) { return (float)(sliderValue(knob_[i]) / 100.0); };
    a.reception = pos(0);
    a.tone = pos(1);
    a.bass = pos(2);
    a.noise = pos(3);
    a.drive = pos(4);
    int r = comboIndex(room_);
    a.room = r <= 0 ? -1 : r - 1;
    int b = comboIndex(battery_);
    a.battery = b < 0 ? 0 : b;
    app_.core.setAdjustments(a);
  }

  void enableSafely(GtkWidget* w, bool on) {
    if ((gtk_widget_get_sensitive(w) != FALSE) == on) return;
    if (!on && app_.focusIsIn(w) && chooser_ && chooser_->firstList()) gtk_widget_grab_focus(chooser_->firstList());
    gtk_widget_set_sensitive(w, on);
  }

  // Shows the core's current radio and knobs (after a change here, in a menu or on Now Playing).
  void syncFromCore() {
    if (!built()) return;
    const auto& set = app_.core.library().settings;
    const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
    if (!p) p = wd::findProfile(wd::kOriginalProfileId);
    if (!p) return;
    syncing_ = true;
    chooser_->sync();
    setCheckSilently(original_, set.bypass);
    bool original = p->id == wd::kOriginalProfileId;
    setLabelText(radioName_, original ? std::string("Original Sound") : wd::radioTitle(*p));
    setLabelText(desc_, p->description);
    std::string band = wd::bandName(p->band);
    std::string plays = "Plays: " + band;
    if (band.find("stereo") == std::string::npos && band.find("mono") == std::string::npos)
      plays += p->stereo ? ", stereo" : ", mono";
    if (p->batteryPowered) plays += ", runs on batteries";
    plays += ".";
    if (set.bypass) plays += " Original Sound is on, so you hear the stream without this radio.";
    setLabelText(plays_, plays);

    wd::Adjustments a = app_.core.adjustments();
    double vals[kKnobCount] = {std::round(a.reception * 100), std::round(a.tone * 100), std::round(a.bass * 100),
                               std::round(a.noise * 100), std::round(a.drive * 100)};
    for (int i = 0; i < kKnobCount; ++i) {
      setSliderSilently(knob_[i], vals[i]);
      enableSafely(knob_[i], !original);
    }
    // Room: the radio's own room first ("Usual for this radio (Kitchen)"), then every room.
    if (roomFor_ != p->id) {
      roomFor_ = p->id;
      std::vector<std::string> rooms = {std::string("Usual for this radio (") + wd::roomName(p->defaultRoom) + ")"};
      for (int r = 0; r < (int)wd::Room::Count; ++r) rooms.push_back(wd::roomName((wd::Room)r));
      fillComboSilently(room_, rooms, 0);
    }
    setComboSilently(room_, a.room < 0 ? 0 : a.room + 1);
    setComboSilently(battery_, std::max(0, std::min(2, a.battery)));
    enableSafely(room_, !original);
    enableSafely(battery_, !original && p->batteryPowered);
    enableSafely(resetBtn_, !original);
    syncing_ = false;
  }

  std::unique_ptr<RadioChooser> chooser_;
  GtkWidget* original_ = nullptr;
  GtkWidget* radioName_ = nullptr;
  GtkWidget* desc_ = nullptr;
  GtkWidget* plays_ = nullptr;
  GtkWidget* knob_[kKnobCount] = {};
  GtkWidget* room_ = nullptr;
  GtkWidget* battery_ = nullptr;
  GtkWidget* resetBtn_ = nullptr;
  std::string roomFor_;
  bool syncing_ = false;
};

std::unique_ptr<Page> makeSoundPage(App& app) { return std::unique_ptr<Page>(new SoundPage(app)); }

}  // namespace wdl
