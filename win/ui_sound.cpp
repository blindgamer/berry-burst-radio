// Berry Burst Radio for Windows — the Radio Sound page: choose a type of radio, a brand and a model, hear it
// live, and adjust its knobs (remembered per radio).
#include "ui.h"

#include <algorithm>
#include <cmath>

namespace wdw {
namespace {

struct KnobInfo {
  const wchar_t* name;
  const wchar_t* low;
  const wchar_t* high;
  int lo, hi;
};

const KnobInfo kKnobs[] = {
    {L"Signal strength", L"Weak", L"Strong", 0, 100},
    {L"Tone", L"Dark", L"Bright", -100, 100},
    {L"Bass", L"Less", L"More", -100, 100},
    {L"Static", L"Less", L"More", -100, 100},
    {L"Drive", L"Clean", L"Overdriven", -100, 100},
};
constexpr int kKnobCount = 5;

std::wstring lower(const wchar_t* s) {
  std::wstring w = s;
  for (auto& c : w) c = (wchar_t)towlower(c);
  return w;
}

}  // namespace

class SoundPage : public Page {
 public:
  explicit SoundPage(App& a) : Page(a, "sound") {}

  void build() override {
    title_ = addStatic(L"Radio Sound", FR_TITLE);
    subtitle_ = addStatic(L"Make any station sound like a real radio. Choose a type of radio, a brand and a model: the "
                          L"station plays through that radio the moment you choose, so you can arrow through them and "
                          L"listen.",
                          FR_BODY);
    markSecondary(subtitle_);
    // three lists, standard list views as in the first release (see RadioChooser in ui.h)
    typeLabel_ = addStatic(L"Type of radio", FR_BOLD);
    type_ = addList(L"Type of radio", {L"Type of radio"}, false);
    brandLabel_ = addStatic(L"Brand", FR_BOLD);
    brand_ = addList(L"Brand", {L"Brand"}, false);
    modelLabel_ = addStatic(L"Model", FR_BOLD);
    model_ = addList(L"Model", {L"Model"}, false);
    original_ = addCheck(L"Original Sound (no radio effects)");
    radioName_ = addStatic(L"", FR_SECTION);
    desc_ = addStatic(L"", FR_BODY);
    plays_ = addStatic(L"", FR_BODY);
    knobsHeading_ = addStatic(L"Adjust this radio", FR_SECTION);
    for (int i = 0; i < kKnobCount; ++i) {
      const KnobInfo& k = kKnobs[i];
      knobLabel_[i] = addStatic(k.name, FR_BODY);
      knobLow_[i] = addStatic(k.low, FR_SMALL, SS_RIGHT);
      knob_[i] = addTrackbar(std::wstring(k.name) + L", " + lower(k.low) + L" to " + lower(k.high), k.lo, k.hi);
      knobHigh_[i] = addStatic(k.high, FR_SMALL);
      markCard(knobLabel_[i]);
      markCard(knobLow_[i]);
      markCard(knob_[i]);
      markCard(knobHigh_[i]);
      markSecondary(knobLow_[i]);
      markSecondary(knobHigh_[i]);
    }
    roomLabel_ = addStatic(L"Room", FR_BODY);
    room_ = addCombo(L"Room");
    batteryLabel_ = addStatic(L"Battery", FR_BODY);
    battery_ = addCombo(L"Battery");
    fillCombo(battery_, {L"Fresh batteries", L"Low batteries", L"Nearly dead batteries"}, 0);
    resetBtn_ = addButton(L"Reset to Factory Sound");
    for (HWND h : {radioName_, desc_, plays_, original_, knobsHeading_, roomLabel_, batteryLabel_}) markCard(h);
    markSecondary(plays_);

    chooser_.attach(hwnd_, type_, brand_, model_, kRadioAnnounceTimer);
    syncFromCore(true);
  }

  HWND firstFocus() override { return type_; }

  int layout(int W, int H) override {
    int M = S(24), pad = S(20), x = M, right = std::max(x + S(420), W - M);
    int y = M;
    int th = measureTextHeight(title_, right - x);
    place(title_, x, y, right - x, th);
    y += th + S(6);
    int sh = measureTextHeight(subtitle_, right - x);
    place(subtitle_, x, y, right - x, sh);
    y += sh + S(18);

    int lineH = measureTextHeight(roomLabel_, 100000);
    // the three radio lists side by side, each with its name above it (the first release had two: Category, Radio)
    int listGap = S(24), room = std::max(S(300), right - x - listGap * 2);
    int typeW = room * 3 / 10, brandW = room * 3 / 10, modelW = room - typeW - brandW;
    int lx[3] = {x, x + typeW + listGap, x + typeW + listGap + brandW + listGap}, lw[3] = {typeW, brandW, modelW};
    HWND labels[3] = {typeLabel_, brandLabel_, modelLabel_}, lists[3] = {type_, brand_, model_};
    for (int i = 0; i < 3; ++i) place(labels[i], lx[i], y, lw[i], lineH);
    y += lineH + S(6);
    int listH = S(250);
    for (int i = 0; i < 3; ++i) {
      place(lists[i], lx[i], y, lw[i], listH);
      listRect_[i] = {lx[i], y, lx[i] + lw[i], y + listH};
    }
    chooser_.sizeColumns();
    y += listH + S(14);
    place(original_, x, y, std::min(right - x, measureTextWidth(original_) + S(30)), S(24));
    y += S(24) + S(16);

    // the chosen radio
    int top = y, ix = x + pad, iw = right - pad - ix;
    int nh = measureTextHeight(radioName_, iw);
    place(radioName_, ix, top + pad, iw, nh);
    int ty = top + pad + nh + S(6);
    int dh = measureTextHeight(desc_, iw);
    place(desc_, ix, ty, iw, dh);
    ty += dh + S(4);
    int ph = measureTextHeight(plays_, iw);
    place(plays_, ix, ty, iw, ph);
    ty += ph + pad;
    infoCard_ = {x, top, right, ty};
    y = ty + S(16);

    // knobs
    top = y;
    int kh = measureTextHeight(knobsHeading_, iw);
    place(knobsHeading_, ix, top + pad, iw, kh);
    int ky = top + pad + kh + S(12);
    int labelW = S(96), lowW = S(80), highW = S(92), gap = S(8);
    int trackX = ix + labelW + lowW + gap * 2;
    int trackW = std::max(S(120), std::min(S(380), right - pad - trackX - highW - gap));
    for (int i = 0; i < kKnobCount; ++i) {
      place(knobLabel_[i], ix, ky + (S(32) - lineH) / 2, labelW, lineH);
      place(knobLow_[i], ix + labelW + gap, ky + (S(32) - lineH) / 2 + S(1), lowW, lineH);
      place(knob_[i], trackX, ky, trackW, S(32));
      place(knobHigh_[i], trackX + trackW + gap, ky + (S(32) - lineH) / 2 + S(1), highW, lineH);
      ky += S(32) + S(8);
    }
    ky += S(6);
    int comboX = ix + labelW + gap;
    int comboW = std::max(S(180), std::min(S(360), right - pad - comboX));
    place(roomLabel_, ix, ky + S(5), labelW, lineH);
    place(room_, comboX, ky, comboW, S(320));
    ky += S(30) + S(10);
    place(batteryLabel_, ix, ky + S(5), labelW, lineH);
    place(battery_, comboX, ky, comboW, S(200));
    ky += S(30) + S(16);
    place(resetBtn_, ix, ky, buttonWidth(resetBtn_, S(120)), S(32));
    ky += S(32) + pad;
    knobCard_ = {x, top, right, ky};
    return ky + M;
  }

  void paint(HDC dc, const RECT& rc) override {
    for (const RECT& r : listRect_) drawFrame(dc, r);
    drawCard(dc, infoCard_);
    drawCard(dc, knobCard_);
  }

  void onDpiChanged() override {
    for (HWND list : {type_, brand_, model_}) setRowHeight(list);
  }

  bool onNotify(NMHDR* nm, LRESULT& result) override {
    if (!chooser_.onNotify(nm)) return false;
    syncFromCore(false);
    result = 0;
    return true;
  }

  void onShow() override { syncFromCore(false); }

  void onTimer(UINT_PTR id) override { chooser_.onTimer(id); }
  void onSoundChanged() override { syncFromCore(false); }

  bool onCommand(int id, int code, HWND ctl) override {
    if (ctl == original_ && code == BN_CLICKED) {
      app_.core.toggleOriginalSound();
      syncFromCore(false);
      return true;
    }
    if (ctl == resetBtn_ && code == BN_CLICKED) {
      SendMessageW(app_.main, WM_COMMAND, MAKEWPARAM(IDM_RESETSOUND, 0), 0);
      syncFromCore(false);
      return true;
    }
    if ((ctl == room_ || ctl == battery_) && code == CBN_SELCHANGE) {
      applyKnobs();
      return true;
    }
    return false;
  }

  void onHScroll(HWND ctl, int code) override {
    for (int i = 0; i < kKnobCount; ++i)
      if (ctl == knob_[i]) applyKnobs();
  }

 private:
  void applyKnobs() {
    wd::Adjustments a = app_.core.adjustments();
    auto pos = [&](int i) { return (float)SendMessageW(knob_[i], TBM_GETPOS, 0, 0) / 100.0f; };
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

  void enableSafely(HWND h, bool on) {
    if (!on && GetFocus() == h) SetFocus(model_);
    if ((IsWindowEnabled(h) != FALSE) != on) EnableWindow(h, on);
  }

  // Shows the core's current radio and knobs (after a change here, in a menu or on Now Playing).
  void syncFromCore(bool force) {
    const auto& set = app_.core.library().settings;
    const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
    if (!p) p = wd::findProfile(wd::kOriginalProfileId);
    if (!p) return;
    chooser_.sync();

    SendMessageW(original_, BM_SETCHECK, set.bypass ? BST_CHECKED : BST_UNCHECKED, 0);
    bool relayout = false;
    std::wstring name = p->id == wd::kOriginalProfileId ? L"Original Sound" : u16(wd::radioTitle(*p));
    relayout |= setTextIfChanged(radioName_, name);
    relayout |= setTextIfChanged(desc_, u16(p->description));
    std::string band = wd::bandName(p->band);
    std::string plays = "Plays: " + band;
    if (band.find("stereo") == std::string::npos && band.find("mono") == std::string::npos)
      plays += p->stereo ? ", stereo" : ", mono";
    if (p->batteryPowered) plays += ", runs on batteries";
    plays += ".";
    if (set.bypass) plays += " Original Sound is on, so you hear the stream without this radio.";
    relayout |= setTextIfChanged(plays_, u16(plays));

    bool original = p->id == wd::kOriginalProfileId;
    wd::Adjustments a = app_.core.adjustments();
    int vals[kKnobCount] = {(int)std::lround(a.reception * 100), (int)std::lround(a.tone * 100),
                            (int)std::lround(a.bass * 100), (int)std::lround(a.noise * 100),
                            (int)std::lround(a.drive * 100)};
    for (int i = 0; i < kKnobCount; ++i) {
      if (GetCapture() != knob_[i] && (int)SendMessageW(knob_[i], TBM_GETPOS, 0, 0) != vals[i])
        SendMessageW(knob_[i], TBM_SETPOS, TRUE, vals[i]);
      enableSafely(knob_[i], !original);
    }
    // Room: the radio's own room first ("Usual for this radio (Kitchen)"), then every room.
    if (roomFor_ != p->id) {
      roomFor_ = p->id;
      std::vector<std::wstring> rooms = {L"Usual for this radio (" + u16(wd::roomName(p->defaultRoom)) + L")"};
      for (int r = 0; r < (int)wd::Room::Count; ++r) rooms.push_back(u16(wd::roomName((wd::Room)r)));
      fillCombo(room_, rooms, 0);
    }
    int roomSel = a.room < 0 ? 0 : a.room + 1;
    if (comboIndex(room_) != roomSel) SendMessageW(room_, CB_SETCURSEL, (WPARAM)roomSel, 0);
    int bat = std::max(0, std::min(2, a.battery));
    if (comboIndex(battery_) != bat) SendMessageW(battery_, CB_SETCURSEL, (WPARAM)bat, 0);
    enableSafely(room_, !original);
    enableSafely(battery_, !original && p->batteryPowered);
    enableSafely(resetBtn_, !original);
    if (relayout) app_.relayout();
  }

  HWND title_ = nullptr, subtitle_ = nullptr, typeLabel_ = nullptr, type_ = nullptr, brandLabel_ = nullptr,
       brand_ = nullptr, modelLabel_ = nullptr, model_ = nullptr, original_ = nullptr, radioName_ = nullptr, desc_ = nullptr, plays_ = nullptr,
       knobsHeading_ = nullptr;
  HWND knobLabel_[kKnobCount] = {}, knobLow_[kKnobCount] = {}, knob_[kKnobCount] = {}, knobHigh_[kKnobCount] = {};
  HWND roomLabel_ = nullptr, room_ = nullptr, batteryLabel_ = nullptr, battery_ = nullptr, resetBtn_ = nullptr;
  RECT infoCard_{}, knobCard_{}, listRect_[3] = {};
  static constexpr UINT_PTR kRadioAnnounceTimer = 7;
  RadioChooser chooser_{app_};
  std::string roomFor_;
};

std::unique_ptr<Page> makeSoundPage(App& app) { return std::unique_ptr<Page>(new SoundPage(app)); }

}  // namespace wdw
