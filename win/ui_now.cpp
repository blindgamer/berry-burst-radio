// Berry Burst Radio for Windows — Now Playing (the main screen) and the player bar under the other pages.
#include "ui.h"

#include <algorithm>
#include <cmath>

namespace wdw {
namespace {

constexpr UINT_PTR kMeterTimer = 1;
constexpr UINT_PTR kRadioAnnounceTimer = 2;  // says which radio plays once arrowing through types or brands pauses

void command(App& app, int id) { SendMessageW(app.main, WM_COMMAND, MAKEWPARAM(id, 0), 0); }

// Disabling the control that has the focus leaves no focus at all (Tab stops working), so move it first.
void enableSafely(HWND h, bool on, HWND fallback) {
  if (!on && GetFocus() == h) SetFocus(fallback);
  if ((IsWindowEnabled(h) != FALSE) != on) EnableWindow(h, on);
}

std::wstring statusText(const wd::PlayerStatus& st) {
  switch (st.state) {
    case wd::PlayState::Stopped: return L"Stopped.";
    case wd::PlayState::Playing:
      if (!st.hdLock) return L"Playing.";
      break;  // an HD radio is locking on: say so
    default: break;
  }
  if (!st.message.empty()) {
    std::string m = st.message;
    if (!m.empty() && m.back() != '.' && m.back() != '!' && m.back() != '?' && !wd::endsWith(m, "\xE2\x80\xA6") &&
        !wd::endsWith(m, "..."))
      m += ".";
    return u16(m);
  }
  return u16(std::string(wd::playStateName(st.state)) + "...");
}

std::wstring soundDescription(App& app) {
  const auto& set = app.core.library().settings;
  const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
  if (set.bypass || !p || p->id == wd::kOriginalProfileId)
    return L"Original sound: the stream exactly as the station sends it, with no radio effects.";
  std::string band = wd::bandName(p->band);
  std::string plays = "Plays: " + band;
  if (band.find("stereo") == std::string::npos && band.find("mono") == std::string::npos)
    plays += p->stereo ? ", stereo" : ", mono";
  if (p->batteryPowered) plays += ", runs on batteries";
  return u16(p->description + " " + plays + ".");
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Now Playing

class NowPlayingPage : public Page {
 public:
  explicit NowPlayingPage(App& a) : Page(a, "now") {}

  void build() override {
    title_ = addStatic(L"Now Playing", FR_TITLE);
    resumeText_ = addStatic(L"", FR_SECTION);
    resumeBtn_ = addButton(L"Resume", true);
    resumeA_ = addButton(L"Favorites");
    resumeB_ = addButton(L"Search");
    name_ = addStatic(L"", FR_STATION, SS_ENDELLIPSIS);
    song_ = addStatic(L"", FR_BODY);
    where_ = addStatic(L"", FR_BODY, SS_ENDELLIPSIS);
    quality_ = addStatic(L"", FR_BODY, SS_ENDELLIPSIS);
    status_ = addStatic(L"", FR_BOLD);
    prevBtn_ = addButton(L"Previous");
    playBtn_ = addButton(L"Play");
    stopBtn_ = addButton(L"Stop");
    nextBtn_ = addButton(L"Next");
    favBtn_ = addButton(L"Add to Favorites");
    recBtn_ = addButton(L"Record");
    recStatus_ = addStatic(kRecordHint, FR_BODY);
    app_.setAccName(prevBtn_, L"Previous favorite");
    app_.setAccName(nextBtn_, L"Next favorite");
    volLabel_ = addStatic(L"Volume", FR_BODY);
    volume_ = addTrackbar(L"Volume", 0, 100);
    mute_ = addCheck(L"Mute");
    // Radio sound: three lists, type of radio, brand and model, standard list views as in the first release.
    // Choosing a row in any of them switches the sound at once.
    typeLabel_ = addStatic(L"Type of radio", FR_BOLD);
    type_ = addList(L"Type of radio", {L"Type of radio"}, false);
    brandLabel_ = addStatic(L"Brand", FR_BOLD);
    brand_ = addList(L"Brand", {L"Brand"}, false);
    modelLabel_ = addStatic(L"Model", FR_BOLD);
    model_ = addList(L"Model", {L"Model"}, false);
    original_ = addCheck(L"Original Sound");
    // Signal strength: how well the station comes in (the radio's Reception knob, also on the Radio Sound page)
    strengthLabel_ = addStatic(L"Signal strength", FR_BODY);
    strength_ = addTrackbar(L"Signal strength, weak to strong", 0, 100);
    strengthHint_ = addStatic(L"", FR_SMALL);
    desc_ = addStatic(L"", FR_BODY);
    signal_ = addStatic(L"", FR_BODY);
    for (HWND h : {resumeText_, name_, song_, where_, quality_, status_, recStatus_, volLabel_, volume_, mute_,
                   typeLabel_, brandLabel_, modelLabel_, original_, strengthLabel_, strength_, strengthHint_, desc_,
                   signal_})
      markCard(h);
    for (HWND h : {where_, quality_, recStatus_, desc_, strengthHint_}) markSecondary(h);
    chooser_.attach(hwnd_, type_, brand_, model_, kRadioAnnounceTimer);
    onSoundChanged();
    refresh(app_.core.player().status(), true);
  }

  HWND firstFocus() override { return resumeVisible_ ? resumeBtn_ : playBtn_; }

  int layout(int W, int H) override {
    int M = S(24), pad = S(20), x = M, right = std::max(x + S(300), W - M);
    int y = M;
    int th = measureTextHeight(title_, right - x);
    place(title_, x, y, right - x, th);
    y += th + S(16);

    // resume card
    if (resumeVisible_) {
      int top = y, ix = x + pad, ir = right - pad;
      int h = measureTextHeight(resumeText_, ir - ix);
      place(resumeText_, ix, top + pad, ir - ix, h);
      int by = flowButtons({resumeBtn_, resumeA_, resumeB_}, ix, top + pad + h + S(14), ir);
      resumeCard_ = {x, top, right, by + pad};
      y = resumeCard_.bottom + S(16);
    } else {
      resumeCard_ = {0, 0, 0, 0};
    }

    // station card
    int top = y;
    logoBox_ = {x + pad, top + pad, x + pad + S(96), top + pad + S(96)};
    int tx = logoBox_.right + S(20), tw = std::max(S(120), right - pad - tx);
    int ty = top + pad;
    int nh = measureTextHeight(name_, 100000);
    place(name_, tx, ty, tw, nh);
    ty += nh + S(4);
    int lineH = measureTextHeight(where_, 100000);
    int sh = windowText(song_).empty() ? 0 : std::min(measureTextHeight(song_, tw), lineH * 3);
    place(song_, tx, ty, tw, sh);
    if (sh) ty += sh + S(4);
    place(where_, tx, ty, tw, lineH);
    ty += lineH + S(2);
    place(quality_, tx, ty, tw, lineH);
    ty += lineH + S(6);
    int sth = measureTextHeight(status_, tw);
    place(status_, tx, ty, tw, sth);
    ty += sth;
    ty = std::max(ty, (int)logoBox_.bottom) + S(18);
    int by = flowButtons({prevBtn_, playBtn_, stopBtn_, nextBtn_, favBtn_}, x + pad, ty, right - pad);
    // Record, with what has been recorded so far beside it
    by += S(10);
    int rbw = buttonWidth(recBtn_, S(88));
    place(recBtn_, x + pad, by, rbw, S(32));
    int rsx = x + pad + rbw + S(12), rsw = std::max(S(120), right - pad - rsx);
    int rsh = measureTextHeight(recStatus_, rsw);
    place(recStatus_, rsx, by + std::max(0, (S(32) - rsh) / 2), rsw, rsh);
    by += std::max(S(32), rsh);
    stationCard_ = {x, top, right, by + pad};
    y = stationCard_.bottom + S(16);

    // sound card
    top = y;
    int ix = x + pad, labelW = S(104), cx = ix + labelW + S(12), ir = right - pad;
    int rowY = top + pad;
    int muteW = measureTextWidth(mute_) + S(30);
    int volW = std::max(S(120), std::min(S(320), ir - cx - muteW - S(20)));
    place(volLabel_, ix, rowY + S(7), labelW, lineH);
    place(volume_, cx, rowY, volW, S(32));
    place(mute_, cx + volW + S(20), rowY + S(4), muteW, S(24));
    rowY += S(32) + S(14);
    // the three radio lists side by side, each with its name above it
    int gap = S(16), room = std::max(S(300), ir - ix - gap * 2);
    int typeW = room * 3 / 10, brandW = room * 3 / 10, modelW = room - typeW - brandW;
    int lx[3] = {ix, ix + typeW + gap, ix + typeW + gap + brandW + gap}, lw[3] = {typeW, brandW, modelW};
    HWND labels[3] = {typeLabel_, brandLabel_, modelLabel_}, lists[3] = {type_, brand_, model_};
    for (int i = 0; i < 3; ++i) place(labels[i], lx[i], rowY, lw[i], lineH);
    rowY += lineH + S(6);
    int listH = S(190);
    for (int i = 0; i < 3; ++i) {
      place(lists[i], lx[i], rowY, lw[i], listH);
      listRect_[i] = {lx[i], rowY, lx[i] + lw[i], rowY + listH};
    }
    chooser_.sizeColumns();
    rowY += listH + S(10);
    place(original_, ix, rowY, measureTextWidth(original_) + S(30), S(24));
    rowY += S(24) + S(14);
    int hintW = S(190);
    int strengthW = std::max(S(120), std::min(S(320), ir - cx - hintW - S(16)));
    place(strengthLabel_, ix, rowY + S(7), labelW, lineH);
    place(strength_, cx, rowY, strengthW, S(32));
    place(strengthHint_, cx + strengthW + S(16), rowY + (S(32) - lineH) / 2 + S(1), hintW, lineH);
    rowY += S(32) + S(10);
    int dh = measureTextHeight(desc_, ir - cx);
    place(desc_, cx, rowY, ir - cx, dh);
    rowY += dh + S(16);
    place(signal_, ix, rowY, S(230), lineH);
    signalBars_ = {ix + S(236), rowY + lineH - S(18), ix + S(236) + S(5 * 10), rowY + lineH};
    levelBars_ = {signalBars_.right + S(36), rowY + lineH / 2 - S(6), signalBars_.right + S(36) + S(180),
                  rowY + lineH / 2 + S(6)};
    if (levelBars_.right > ir) levelBars_ = {0, 0, 0, 0};
    rowY += lineH + pad;
    soundCard_ = {x, top, right, rowY};
    return soundCard_.bottom + M;
  }

  void onShow() override {
    SetTimer(hwnd_, kMeterTimer, 100, nullptr);
    refresh(app_.core.player().status(), true);
  }
  void onHide() override { KillTimer(hwnd_, kMeterTimer); }

  bool onCommand(int id, int code, HWND ctl) override {
    if (ctl == resumeBtn_ && code == BN_CLICKED) {
      if (hasLast_) app_.core.resumeLast();
      else app_.showPageById("popular", true);
    } else if (ctl == resumeA_ && code == BN_CLICKED) {
      app_.showPageById(hasLast_ ? "favorites" : "near", true);
      return true;
    } else if (ctl == resumeB_ && code == BN_CLICKED) {
      app_.showPageById("search", true);
      return true;
    } else if (ctl == prevBtn_ && code == BN_CLICKED) {
      command(app_, IDM_PREV);
    } else if (ctl == playBtn_ && code == BN_CLICKED) {
      command(app_, IDM_PLAYPAUSE);
    } else if (ctl == stopBtn_ && code == BN_CLICKED) {
      command(app_, IDM_STOP);
    } else if (ctl == nextBtn_ && code == BN_CLICKED) {
      command(app_, IDM_NEXT);
    } else if (ctl == favBtn_ && code == BN_CLICKED) {
      app_.core.toggleFavoriteCurrent();
    } else if (ctl == recBtn_ && code == BN_CLICKED) {
      command(app_, IDM_RECORD);
    } else if (ctl == mute_ && code == BN_CLICKED) {
      app_.core.toggleMute();
    } else if (ctl == original_ && code == BN_CLICKED) {
      app_.core.toggleOriginalSound();
    } else {
      return false;
    }
    onSoundChanged();
    refresh(app_.core.player().status(), false);
    return true;
  }

  bool onNotify(NMHDR* nm, LRESULT& result) override {
    if (!chooser_.onNotify(nm)) return false;
    onSoundChanged();
    refresh(app_.core.player().status(), false);
    result = 0;
    return true;
  }

  void onDpiChanged() override {
    for (HWND list : {type_, brand_, model_}) setRowHeight(list);
  }

  void onHScroll(HWND ctl, int code) override {
    if (ctl == volume_) {
      int v = (int)SendMessageW(volume_, TBM_GETPOS, 0, 0);
      app_.core.setVolume(v / 100.0f);
    } else if (ctl == strength_) {
      int v = (int)SendMessageW(strength_, TBM_GETPOS, 0, 0);
      wd::Adjustments a = app_.core.adjustments();
      if (std::fabs(a.reception - v / 100.0f) > 0.001f) {
        a.reception = v / 100.0f;
        app_.core.setAdjustments(a);
      }
      setTextIfChanged(strengthHint_, u16(wd::signalStrengthWords(v)));
    }
  }

  void onTick(const wd::PlayerStatus& st) override { refresh(st, false); }
  void onLibraryChanged() override { refresh(app_.core.player().status(), false); }

  void onSoundChanged() override {
    const auto& set = app_.core.library().settings;
    int v = (int)std::lround(set.volume * 100);
    if (GetCapture() != volume_ && (int)SendMessageW(volume_, TBM_GETPOS, 0, 0) != v)
      SendMessageW(volume_, TBM_SETPOS, TRUE, v);
    SendMessageW(mute_, BM_SETCHECK, set.muted ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(original_, BM_SETCHECK, set.bypass ? BST_CHECKED : BST_UNCHECKED, 0);
    chooser_.sync();
    bool radioOn = !set.bypass && set.profileId != wd::kOriginalProfileId;
    int sv = (int)std::lround(app_.core.adjustments().reception * 100);
    if (GetCapture() != strength_ && (int)SendMessageW(strength_, TBM_GETPOS, 0, 0) != sv)
      SendMessageW(strength_, TBM_SETPOS, TRUE, sv);
    setTextIfChanged(strengthHint_, radioOn ? u16(wd::signalStrengthWords(sv)) : std::wstring());
    enableSafely(strength_, radioOn, model_);
    if (setTextIfChanged(desc_, soundDescription(app_))) app_.relayout();
  }

  void paint(HDC dc, const RECT& rc) override {
    if (resumeVisible_) drawCard(dc, resumeCard_);
    drawCard(dc, stationCard_);
    drawLogo(dc, logoBox_);
    drawCard(dc, soundCard_);
    for (const RECT& r : listRect_) drawFrame(dc, r);
    const Theme& t = app_.theme;
    HBRUSH on = CreateSolidBrush(t.accent), off = CreateSolidBrush(t.border);
    // signal: five rising bars
    int bw = S(7), gap = S(3);
    for (int i = 0; i < 5; ++i) {
      int h = S(6) + i * S(3);
      RECT b = {signalBars_.left + i * (bw + gap), signalBars_.bottom - h, signalBars_.left + i * (bw + gap) + bw,
                signalBars_.bottom};
      FillRect(dc, &b, i < bars_ ? on : off);
    }
    // level: left and right channel
    if (levelBars_.right > levelBars_.left) {
      int lh = (levelBars_.bottom - levelBars_.top - S(2)) / 2;
      for (int ch = 0; ch < 2; ++ch) {
        float lv = ch == 0 ? levelL_ : levelR_;
        RECT full = {levelBars_.left, levelBars_.top + ch * (lh + S(2)), levelBars_.right,
                     levelBars_.top + ch * (lh + S(2)) + lh};
        FillRect(dc, &full, off);
        RECT part = full;
        part.right = full.left + (int)std::lround((full.right - full.left) * std::max(0.0f, std::min(1.0f, lv)));
        if (part.right > part.left) FillRect(dc, &part, on);
      }
    }
    DeleteObject(on);
    DeleteObject(off);
  }

  void onTimer(UINT_PTR id) override {
    if (id == kMeterTimer) meters(app_.core.player().status());
    chooser_.onTimer(id);
  }

 private:
  void refresh(const wd::PlayerStatus& st, bool force) {
    wd::AppCore& core = app_.core;
    bool active = core.player().active();
    bool relayout = false;

    // resume card: shown while nothing plays
    bool wantResume = !active;
    hasLast_ = core.canResume();
    if (hasLast_) {
      wd::Station last = core.library().lastStation();
      setTextIfChanged(resumeText_, L"Pick up where you left off.");
      if (setTextIfChanged(resumeBtn_, escapeAmp(L"Resume " + u16(core.library().displayName(last))))) relayout = true;
      if (setTextIfChanged(resumeA_, L"Favorites")) relayout = true;
      if (setTextIfChanged(resumeB_, L"Search")) relayout = true;
      show(resumeB_, true);
    } else {
      setTextIfChanged(resumeText_, L"Welcome to " + u16(wd::kAppName) + L". Choose a station to start.");
      if (setTextIfChanged(resumeBtn_, L"Popular Worldwide")) relayout = true;
      if (setTextIfChanged(resumeA_, L"Near Me")) relayout = true;
      if (setTextIfChanged(resumeB_, L"Search")) relayout = true;
    }
    if (wantResume != resumeVisible_ || force) {
      HWND f = GetFocus();
      bool focusInCard = f && (f == resumeBtn_ || f == resumeA_ || f == resumeB_);
      resumeVisible_ = wantResume;
      for (HWND h : {resumeText_, resumeBtn_, resumeA_, resumeB_}) ShowWindow(h, wantResume ? SW_SHOWNA : SW_HIDE);
      if (!wantResume && focusInCard) SetFocus(playBtn_);
      relayout = true;
    }

    // station card
    wd::Station cur = st.station.empty() ? core.currentStation() : st.station;
    std::wstring name = cur.empty() ? L"No station chosen yet" : u16(core.library().displayName(cur));
    setTextIfChanged(name_, name);
    std::wstring song;
    if (st.state != wd::PlayState::Stopped && !st.title.empty()) song = L"Now playing: " + u16(st.title);
    if (setTextIfChanged(song_, song)) relayout = true;
    std::string where = cur.location();
    std::string genre = cur.genre();
    if (!genre.empty()) where += (where.empty() ? "" : " \xC2\xB7 ") + genre;
    setTextIfChanged(where_, u16(where));
    std::string q = (st.state != wd::PlayState::Stopped && !st.streamInfo.empty()) ? st.streamInfo : cur.quality();
    std::string hd = cur.hdChannel();
    if (!hd.empty() && q.find(hd) == std::string::npos) q = q.empty() ? hd : hd + " \xC2\xB7 " + q;
    setTextIfChanged(quality_, u16(q));
    if (setTextIfChanged(status_, cur.empty() && st.state == wd::PlayState::Stopped ? L"" : statusText(st))) relayout = true;
    if (setTextIfChanged(playBtn_, active ? L"Pause" : L"Play")) relayout = true;
    bool fav = !cur.empty() && core.library().isFavorite(cur);
    if (setTextIfChanged(favBtn_, fav ? L"Remove from Favorites" : L"Add to Favorites")) relayout = true;
    enableSafely(favBtn_, !cur.empty(), playBtn_);
    enableSafely(stopBtn_, active, playBtn_);
    bool recording = core.isRecording();
    if (setTextIfChanged(recBtn_, recording ? L"Stop Recording" : L"Record")) relayout = true;
    setTextIfChanged(recStatus_, recording ? u16(core.recordingStatusText()) : std::wstring(kRecordHint));
    bool haveFavs = !core.library().favorites.empty();
    enableSafely(prevBtn_, haveFavs, playBtn_);
    enableSafely(nextBtn_, haveFavs, playBtn_);
    if (relayout) app_.relayout();
  }

  void meters(const wd::PlayerStatus& st) {
    bool playing = st.state == wd::PlayState::Playing;
    int bars = playing ? std::max(0, std::min(5, (int)std::lround(st.signal * 5))) : 0;
    if (bars != bars_ || signalText_.empty()) {
      bars_ = bars;
      signalText_ = playing ? L"Signal: " + std::to_wstring(bars) + L" of 5 bars" : L"Signal: none";
      setTextIfChanged(signal_, signalText_);
      InvalidateRect(hwnd_, &signalBars_, TRUE);
    }
    float l = playing ? st.levelL : 0, r = playing ? st.levelR : 0;
    float nl = std::max(l, levelL_ * 0.8f), nr = std::max(r, levelR_ * 0.8f);
    if (std::fabs(nl - levelL_) > 0.004f || std::fabs(nr - levelR_) > 0.004f) {
      levelL_ = nl < 0.004f ? 0 : nl;
      levelR_ = nr < 0.004f ? 0 : nr;
      InvalidateRect(hwnd_, &levelBars_, TRUE);
    }
  }

  HWND title_ = nullptr;
  HWND resumeText_ = nullptr, resumeBtn_ = nullptr, resumeA_ = nullptr, resumeB_ = nullptr;
  HWND name_ = nullptr, song_ = nullptr, where_ = nullptr, quality_ = nullptr, status_ = nullptr;
  HWND prevBtn_ = nullptr, playBtn_ = nullptr, stopBtn_ = nullptr, nextBtn_ = nullptr, favBtn_ = nullptr;
  HWND recBtn_ = nullptr, recStatus_ = nullptr;
  static constexpr const wchar_t* kRecordHint = L"Records the station you are listening to. Settings, Recording, says how.";
  HWND volLabel_ = nullptr, volume_ = nullptr, mute_ = nullptr, original_ = nullptr, desc_ = nullptr,
       signal_ = nullptr;
  HWND typeLabel_ = nullptr, type_ = nullptr, brandLabel_ = nullptr, brand_ = nullptr, modelLabel_ = nullptr,
       model_ = nullptr;
  HWND strengthLabel_ = nullptr, strength_ = nullptr, strengthHint_ = nullptr;
  RECT listRect_[3] = {};
  RadioChooser chooser_{app_};
  RECT resumeCard_{}, stationCard_{}, soundCard_{}, logoBox_{}, signalBars_{}, levelBars_{};
  bool resumeVisible_ = false, hasLast_ = false;
  int bars_ = 0;
  float levelL_ = 0, levelR_ = 0;
  std::wstring signalText_;
};

// ---------------------------------------------------------------------------------------------
// Player bar (under every page except Now Playing)

class PlayerBar : public Page {
 public:
  explicit PlayerBar(App& a) : Page(a, "bar") {}

  COLORREF background() const override { return app_.theme.card; }

  void build() override {
    text_ = addStatic(L"", FR_BOLD, SS_ENDELLIPSIS);
    prevBtn_ = addButton(L"Previous");
    playBtn_ = addButton(L"Play");
    stopBtn_ = addButton(L"Stop");
    nextBtn_ = addButton(L"Next");
    fav_ = addCheck(L"Favorite");
    volLabel_ = addStatic(L"Volume", FR_BODY);
    volume_ = addTrackbar(L"Volume", 0, 100);
    app_.setAccName(prevBtn_, L"Previous favorite");
    app_.setAccName(nextBtn_, L"Next favorite");
    app_.setAccName(fav_, L"Favorite (the playing station)");
    onSoundChanged();
    onTick(app_.core.player().status());
  }

  int layout(int W, int H) override {
    int pad = S(16), gap = S(8);
    int lineH = measureTextHeight(text_, 100000);
    place(text_, pad, S(10), std::max(0, W - 2 * pad), lineH);
    int y = S(40), x = pad, bh = S(32);
    for (HWND b : {prevBtn_, playBtn_, stopBtn_, nextBtn_}) {
      int w = buttonWidth(b, S(72));
      place(b, x, y, w, bh);
      x += w + gap;
    }
    x += S(8);
    int favW = measureTextWidth(fav_) + S(30);
    place(fav_, x, y + (bh - S(24)) / 2, favW, S(24));
    x += favW + S(16);
    int labelW = measureTextWidth(volLabel_) + S(4);
    int volW = std::max(S(90), std::min(S(170), W - pad - x - labelW - S(8)));
    int vx = std::max(x + labelW + S(8), W - pad - volW);
    place(volLabel_, vx - labelW - S(8), y + (bh - lineH) / 2, labelW, lineH);
    place(volume_, vx, y, volW, bh);
    return H;
  }

  void paint(HDC dc, const RECT& rc) override {
    RECT line = {rc.left, rc.top, rc.right, rc.top + 1};
    HBRUSH b = CreateSolidBrush(app_.theme.border);
    FillRect(dc, &line, b);
    DeleteObject(b);
  }

  bool onCommand(int id, int code, HWND ctl) override {
    if (code != BN_CLICKED) return false;
    if (ctl == prevBtn_) command(app_, IDM_PREV);
    else if (ctl == playBtn_) command(app_, IDM_PLAYPAUSE);
    else if (ctl == stopBtn_) command(app_, IDM_STOP);
    else if (ctl == nextBtn_) command(app_, IDM_NEXT);
    else if (ctl == fav_) app_.core.toggleFavoriteCurrent();
    else return false;
    onTick(app_.core.player().status());
    return true;
  }

  void onHScroll(HWND ctl, int code) override {
    if (ctl != volume_) return;
    app_.core.setVolume((int)SendMessageW(volume_, TBM_GETPOS, 0, 0) / 100.0f);
  }

  void onSoundChanged() override {
    int v = (int)std::lround(app_.core.library().settings.volume * 100);
    if (GetCapture() != volume_ && (int)SendMessageW(volume_, TBM_GETPOS, 0, 0) != v)
      SendMessageW(volume_, TBM_SETPOS, TRUE, v);
  }

  void onLibraryChanged() override { onTick(app_.core.player().status()); }

  void onTick(const wd::PlayerStatus& st) override {
    wd::AppCore& core = app_.core;
    bool active = core.player().active();
    wd::Station cur = st.station.empty() ? core.currentStation() : st.station;
    std::wstring t;
    if (cur.empty()) {
      t = L"Nothing is playing.";
    } else {
      t = u16(core.library().displayName(cur));
      if (st.state != wd::PlayState::Stopped && !st.title.empty()) t += L"  \x2014  " + u16(st.title);
      else if (st.state != wd::PlayState::Playing) t += L"  \x2014  " + statusText(st);
    }
    setTextIfChanged(text_, t);
    bool relayout = setTextIfChanged(playBtn_, active ? L"Pause" : L"Play");
    bool fav = !cur.empty() && core.library().isFavorite(cur);
    if ((SendMessageW(fav_, BM_GETCHECK, 0, 0) == BST_CHECKED) != fav)
      SendMessageW(fav_, BM_SETCHECK, fav ? BST_CHECKED : BST_UNCHECKED, 0);
    enableSafely(fav_, !cur.empty(), playBtn_);
    enableSafely(stopBtn_, active, playBtn_);
    bool haveFavs = !core.library().favorites.empty();
    enableSafely(prevBtn_, haveFavs, playBtn_);
    enableSafely(nextBtn_, haveFavs, playBtn_);
    if (relayout) {
      RECT rc;
      GetClientRect(hwnd_, &rc);
      layout(rc.right, rc.bottom);
    }
  }

 private:
  HWND text_ = nullptr, prevBtn_ = nullptr, playBtn_ = nullptr, stopBtn_ = nullptr, nextBtn_ = nullptr, fav_ = nullptr,
       volLabel_ = nullptr, volume_ = nullptr;
};

std::unique_ptr<Page> makeNowPlayingPage(App& app) { return std::unique_ptr<Page>(new NowPlayingPage(app)); }
std::unique_ptr<Page> makePlayerBar(App& app) { return std::unique_ptr<Page>(new PlayerBar(app)); }

}  // namespace wdw
