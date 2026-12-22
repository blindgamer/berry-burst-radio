// Berry Burst Radio for Mac — Now Playing, the main screen: resume card, station card, transport,
// volume, radio sound and meters.
#import "ui_common.h"

#include <cmath>

@implementation WDNowPlayingPage {
  // resume / welcome card
  NSView* _resumeCard;
  NSTextField* _resumeHeading;
  NSButton* _resumeButton;
  NSButton* _choice1;
  NSButton* _choice2;
  NSButton* _choice3;
  // station card
  NSImageView* _logo;
  NSTextField* _name;
  NSTextField* _song;
  NSTextField* _where;
  NSTextField* _quality;
  NSTextField* _status;
  // controls
  NSButton* _prev;
  NSButton* _play;
  NSButton* _stop;
  NSButton* _next;
  NSButton* _fav;
  NSButton* _record;
  NSTextField* _recStatus;
  WDKnobSlider* _volume;
  NSButton* _mute;
  WDRadioChooser* _chooser;  // Type of radio, Brand, Model
  WDKnobSlider* _strength;   // signal strength (the radio's Reception knob)
  NSStackView* _strengthRow;
  NSButton* _original;
  NSTextField* _soundInfo;
  NSStackView* _signalRow;
  NSLevelIndicator* _signal;
  NSLevelIndicator* _levelL;
  NSLevelIndicator* _levelR;
  std::string _logoKey;
  std::string _soundKey;
  int _signalBars;
}

static const CGFloat kLabelWidth = 100;

static void setText(NSTextField* t, NSString* s) {
  if (![t.stringValue isEqualToString:s]) t.stringValue = s;
}

- (void)loadView {
  NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 800, 600)];
  scroll.hasVerticalScroller = YES;
  scroll.autohidesScrollers = YES;
  scroll.drawsBackground = NO;

  NSTextField* title = WDPageTitle(@"Now Playing");

  // Resume / welcome card
  _resumeHeading = WDLabel(@"Pick up where you left off", 17, NSFontWeightSemibold);
  _resumeButton = WDButton(@"Resume", @"play.fill", self, @selector(resume:));
  // Return resumes while the card is showing (set in -tick, cleared when the card hides)
  _choice1 = WDButton(@"Favorites", @"heart", self, @selector(choice:));
  _choice2 = WDButton(@"Search", @"magnifyingglass", self, @selector(choice:));
  _choice3 = WDButton(@"Near Me", @"location", self, @selector(choice:));
  NSStackView* resumeButtons = WDRow(@[ _resumeButton, _choice1, _choice2, _choice3 ], 10);
  _resumeCard = WDCard(WDStack(@[ _resumeHeading, resumeButtons ], 12));

  // Station card
  _logo = [NSImageView imageViewWithImage:WDSymbol(@"radio", 44) ?: [NSImage new]];
  _logo.imageScaling = NSImageScaleProportionallyUpOrDown;
  _logo.wantsLayer = YES;
  _logo.layer.cornerRadius = 14;
  _logo.layer.masksToBounds = YES;
  _logo.accessibilityElement = NO;
  [_logo.widthAnchor constraintEqualToConstant:96].active = YES;
  [_logo.heightAnchor constraintEqualToConstant:96].active = YES;
  _name = WDLabel(@"Nothing playing", 26, NSFontWeightSemibold);
  _song = WDLabel(@"", 15, NSFontWeightRegular);
  _where = WDSecondaryLabel(@"");
  _quality = WDSecondaryLabel(@"");
  _status = WDSecondaryLabel(@"");
  NSStackView* info = WDStack(@[ _name, _song, _where, _quality, _status ], 4);
  [info setCustomSpacing:8 afterView:_name];
  NSStackView* stationRow = WDRow(@[ _logo, info ], 20);
  stationRow.alignment = NSLayoutAttributeTop;

  // Transport
  _prev = WDButton(@"Previous Favorite", @"backward.fill", gApp, NSSelectorFromString(@"previousFavorite:"));
  _play = WDButton(@"Play", @"play.fill", gApp, NSSelectorFromString(@"togglePlay:"));
  _stop = WDButton(@"Stop", @"stop.fill", gApp, NSSelectorFromString(@"stopPlaying:"));
  _next = WDButton(@"Next Favorite", @"forward.fill", gApp, NSSelectorFromString(@"nextFavorite:"));
  _fav = WDButton(@"Add to Favorites", @"heart", self, @selector(toggleFav:));
  NSStackView* transport = WDRow(@[ _prev, _play, _stop, _next, _fav ], 10);
  [transport setCustomSpacing:24 afterView:_next];
  // Recording: the button and what has been recorded so far
  _record = WDButton(@"Record", @"record.circle", gApp, NSSelectorFromString(@"toggleRecording:"));
  _recStatus = WDSecondaryLabel(@"Records the station you are listening to. Settings, Recording, says how.");
  NSStackView* recordRow = WDRow(@[ _record, _recStatus ], 12);

  // Volume
  _volume = WDSlider(@"Volume", 0, 100, self, @selector(volumeChanged:));
  _volume.step = 5;
  _volume.describe = ^NSString*(double v) {
    return [NSString stringWithFormat:@"%d percent", (int)std::lround(v)];
  };
  [_volume.widthAnchor constraintEqualToConstant:260].active = YES;
  _mute = WDCheckbox(@"Mute", self, @selector(muteChanged:));
  NSTextField* volLabel = WDLabel(@"Volume", 13, NSFontWeightRegular);
  [volLabel.widthAnchor constraintEqualToConstant:kLabelWidth].active = YES;
  NSStackView* volumeRow = WDRow(@[ volLabel, _volume, _mute ], 12);

  // Radio sound: type of radio, brand, model. Choosing any of them switches the sound at once.
  __weak WDNowPlayingPage* weakSelf = self;
  _chooser = [WDRadioChooser new];
  _chooser.onChange = ^{
    [weakSelf soundChanged];
  };
  _original = WDCheckbox(@"Original Sound", self, @selector(originalChanged:));
  NSArray<NSStackView*>* radioRows = [_chooser rowsWithLabelWidth:kLabelWidth modelRowExtra:_original];
  _strength = WDSlider(@"Signal strength", 0, 100, self, @selector(strengthChanged:));
  _strength.step = 5;
  _strength.continuous = YES;
  _strength.describe = ^NSString*(double v) {
    return WDSignalStrengthWords(v);
  };
  [_strength.widthAnchor constraintEqualToConstant:260].active = YES;
  NSTextField* strengthLabel = WDLabel(@"Signal strength", 13, NSFontWeightRegular);
  [strengthLabel.widthAnchor constraintEqualToConstant:kLabelWidth].active = YES;
  _strengthRow = WDRow(@[ strengthLabel, _strength ], 12);
  _soundInfo = WDWrappingLabel(@"", 13);
  [_soundInfo.widthAnchor constraintLessThanOrEqualToConstant:560].active = YES;

  // Meters
  _signal = [[NSLevelIndicator alloc] initWithFrame:NSMakeRect(0, 0, 100, 16)];
  _signal.levelIndicatorStyle = NSLevelIndicatorStyleDiscreteCapacity;
  _signal.minValue = 0;
  _signal.maxValue = 5;
  _signal.warningValue = 6;
  _signal.criticalValue = 7;
  _signal.accessibilityLabel = @"Signal";
  [_signal.widthAnchor constraintEqualToConstant:120].active = YES;
  NSTextField* sigLabel = WDLabel(@"Signal", 13, NSFontWeightRegular);
  [sigLabel.widthAnchor constraintEqualToConstant:kLabelWidth].active = YES;
  _signalRow = WDRow(@[ sigLabel, _signal ], 12);
  _levelL = [self levelMeter];
  _levelR = [self levelMeter];
  NSTextField* levLabel = WDLabel(@"Level", 13, NSFontWeightRegular);
  levLabel.accessibilityElement = NO;  // the level meters are only a picture of the sound
  [levLabel.widthAnchor constraintEqualToConstant:kLabelWidth].active = YES;
  NSStackView* levelRow = WDRow(@[ levLabel, WDStack(@[ _levelL, _levelR ], 3) ], 12);

  NSStackView* controls = WDStack(@[ transport, recordRow, volumeRow, radioRows[0], radioRows[1], radioRows[2],
                                      _strengthRow, _soundInfo, _signalRow, levelRow ], 14);
  [controls setCustomSpacing:10 afterView:transport];
  [controls setCustomSpacing:22 afterView:recordRow];
  [controls setCustomSpacing:8 afterView:radioRows[0]];
  [controls setCustomSpacing:8 afterView:radioRows[1]];
  [controls setCustomSpacing:10 afterView:radioRows[2]];
  [controls setCustomSpacing:6 afterView:_strengthRow];
  [controls setCustomSpacing:18 afterView:_soundInfo];
  NSView* stationCard = WDCard(WDStack(@[ stationRow, controls ], 22));

  NSStackView* page = WDStack(@[ title, _resumeCard, stationCard ], 18);
  page.edgeInsets = NSEdgeInsetsMake(20, 24, 24, 24);
  WDFlippedDocument(scroll, page);
  // cards span the page width
  for (NSView* v in @[ _resumeCard, stationCard ])
    [v.trailingAnchor constraintEqualToAnchor:page.trailingAnchor constant:-24].active = YES;
  self.view = scroll;
}

- (NSLevelIndicator*)levelMeter {
  NSLevelIndicator* l = [[NSLevelIndicator alloc] initWithFrame:NSMakeRect(0, 0, 260, 6)];
  l.levelIndicatorStyle = NSLevelIndicatorStyleContinuousCapacity;
  l.minValue = 0;
  l.maxValue = 1;
  l.warningValue = 0.8;
  l.criticalValue = 0.97;
  l.accessibilityElement = NO;
  [l.widthAnchor constraintEqualToConstant:260].active = YES;
  [l.heightAnchor constraintEqualToConstant:6].active = YES;
  return l;
}

// ------------------------------------------------------------------------------------------------
- (void)pageDidAppear {
  [self tick];
}

- (void)focusFirstControl {
  [self tick];
  NSButton* target = _resumeCard.hidden ? _play : _resumeButton;
  [self.view.window makeFirstResponder:target];
}

- (void)libraryChanged {
  [self tick];
}

- (void)tick {
  if (!gCore) return;
  wd::PlayerStatus st = gCore->player().status();
  wd::Station s = gCore->currentStation();
  bool active = gCore->player().active();
  const auto& set = gCore->library().settings;

  // Resume / welcome card
  bool showCard = !active;
  if (showCard) {
    if (st.state == wd::PlayState::Failed && !s.empty()) {
      setText(_resumeHeading, [NSString stringWithFormat:@"Couldn't play %@", NS(gCore->library().displayName(s))]);
      [self setButton:_resumeButton title:@"Try Again" symbol:@"arrow.clockwise"];
      [self setButton:_choice1 title:@"Favorites" symbol:@"heart"];
      [self setButton:_choice2 title:@"Search" symbol:@"magnifyingglass"];
      _resumeButton.hidden = NO;
      _choice3.hidden = YES;
    } else if (gCore->canResume()) {
      wd::Station last = s.empty() ? gCore->library().lastStation() : s;
      setText(_resumeHeading, @"Pick up where you left off");
      [self setButton:_resumeButton
                title:[NSString stringWithFormat:@"Resume %@", NS(gCore->library().displayName(last))]
               symbol:@"play.fill"];
      [self setButton:_choice1 title:@"Favorites" symbol:@"heart"];
      [self setButton:_choice2 title:@"Search" symbol:@"magnifyingglass"];
      _resumeButton.hidden = NO;
      _choice3.hidden = YES;
    } else {
      setText(_resumeHeading, @"Welcome to Berry Burst Radio. Choose a station to start.");
      _resumeButton.hidden = YES;
      [self setButton:_choice1 title:@"Popular Worldwide" symbol:@"flame"];
      [self setButton:_choice2 title:@"Near Me" symbol:@"location"];
      [self setButton:_choice3 title:@"Search" symbol:@"magnifyingglass"];
      _choice3.hidden = NO;
    }
  }
  NSString* returnKey = showCard && !_resumeButton.hidden ? @"\r" : @"";
  if (![_resumeButton.keyEquivalent isEqualToString:returnKey]) _resumeButton.keyEquivalent = returnKey;
  if (_resumeCard.hidden == showCard) {
    NSResponder* fr = self.view.window.firstResponder;
    BOOL focusInCard = [fr isKindOfClass:[NSView class]] && [(NSView*)fr isDescendantOf:_resumeCard];
    _resumeCard.hidden = !showCard;
    // The button that had focus just went away: keep the keyboard on the Play/Pause button.
    if (!showCard && focusInCard) [self.view.window makeFirstResponder:_play];
  }

  // Station card
  NSString* name = s.empty() ? @"Nothing playing" : NS(gCore->library().displayName(s));
  setText(_name, name);
  NSString* song = @"";
  if (active && !st.title.empty()) song = [NSString stringWithFormat:@"Now playing: %@", NS(st.title)];
  setText(_song, song);
  _song.hidden = song.length == 0;
  std::string where = s.location();
  std::string genre = s.genre(3);
  if (!genre.empty()) where += (where.empty() ? "" : " \xC2\xB7 ") + genre;
  setText(_where, NS(where));
  _where.hidden = where.empty();
  std::string quality = active && !st.streamInfo.empty() ? st.streamInfo : s.quality();
  if (s.isHdRadio()) quality += (quality.empty() ? "" : " \xC2\xB7 ") + std::string("HD Radio ") + s.hdChannel();
  setText(_quality, NS(quality));
  _quality.hidden = quality.empty();
  NSString* status;
  switch (st.state) {
    case wd::PlayState::Stopped: status = s.empty() ? @"Choose a station to start." : @"Stopped."; break;
    default: status = NS(st.message); break;
  }
  setText(_status, status);
  std::string logoKey = s.key() + "|" + s.favicon;
  if (logoKey != _logoKey) {
    _logoKey = logoKey;
    WDLoadFavicon(s.favicon, _logo, WDSymbol(@"radio", 44));
  }

  // Transport
  [self setButton:_play title:active ? @"Pause" : @"Play" symbol:active ? @"pause.fill" : @"play.fill"];
  _stop.enabled = active;
  bool haveFavs = !gCore->library().favorites.empty();
  _prev.enabled = haveFavs;
  _next.enabled = haveFavs;
  bool fav = gCore->currentIsFavorite();
  [self setButton:_fav title:fav ? @"Remove from Favorites" : @"Add to Favorites" symbol:fav ? @"heart.fill" : @"heart"];
  _fav.enabled = !s.empty();
  bool recording = gCore->isRecording();
  [self setButton:_record title:recording ? @"Stop Recording" : @"Record" symbol:recording ? @"stop.circle" : @"record.circle"];
  NSString* rec = recording ? NS(gCore->recordingStatusText())
                            : @"Records the station you are listening to. Settings, Recording, says how.";
  setText(_recStatus, rec);

  // Volume
  double vol = set.volume * 100;
  if (std::fabs(_volume.doubleValue - vol) > 0.5 && self.view.window.firstResponder != _volume) _volume.doubleValue = vol;
  NSControlStateValue m = set.muted ? NSControlStateValueOn : NSControlStateValueOff;
  if (_mute.state != m) _mute.state = m;

  // Radio sound
  std::string soundKey = set.profileId + (set.bypass ? "|b" : "|r");
  if (soundKey != _soundKey) {
    _soundKey = soundKey;
    [_chooser sync];
    bool isOriginal = set.profileId == wd::kOriginalProfileId;
    _original.state = set.bypass || isOriginal ? NSControlStateValueOn : NSControlStateValueOff;
    _original.enabled = !isOriginal;
    const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
    std::string info;
    if (p && !isOriginal) {
      info = p->description;
      info += " " + STD(WDPlaysLine(*p));
      if (set.bypass) info = "Original Sound is on, so you hear the station as broadcast. " + info;
    } else {
      info = "You hear each station exactly as it is broadcast. Choose a radio to hear it the way that radio would play it.";
    }
    setText(_soundInfo, NS(info));
  }

  // Signal strength: the radio's Reception knob (also on the Radio Sound page)
  bool radioOn = !set.bypass && set.profileId != wd::kOriginalProfileId;
  if (_strength.enabled != radioOn) _strength.enabled = radioOn;
  double strength = gCore->adjustments().reception * 100.0;
  if (std::fabs(_strength.doubleValue - strength) > 0.5 && self.view.window.firstResponder != _strength)
    _strength.doubleValue = strength;

  // Meters
  _signalRow.hidden = !radioOn;
  int bars = active ? (int)std::lround(st.signal * 5) : 0;
  if (bars != _signalBars || _signal.intValue != bars) {
    _signalBars = bars;
    _signal.intValue = bars;
    _signal.accessibilityValueDescription = [NSString stringWithFormat:@"%d of 5 bars", bars];
  }
  _levelL.doubleValue = active ? st.levelL : 0;
  _levelR.doubleValue = active ? st.levelR : 0;
}

- (void)setButton:(NSButton*)b title:(NSString*)t symbol:(NSString*)sym {
  if ([b.title isEqualToString:t]) return;
  b.title = t;
  b.accessibilityLabel = t;
  b.image = WDSymbol(sym, 14);
}

// ------------------------------------------------------------------------------------------------
- (void)resume:(id)sender {
  wd::PlayerStatus st = gCore->player().status();
  wd::Station s = gCore->currentStation();
  if (st.state == wd::PlayState::Failed && !s.empty()) gCore->play(s);
  else gCore->resumeLast();
}

- (void)choice:(NSButton*)sender {
  NSString* t = sender.title;
  if ([t isEqualToString:@"Favorites"]) [gApp showPageId:@"favorites"];
  else if ([t isEqualToString:@"Search"]) [NSApp sendAction:NSSelectorFromString(@"goSearch:") to:gApp from:self];
  else if ([t isEqualToString:@"Near Me"]) [gApp showPageId:@"near"];
  else if ([t isEqualToString:@"Popular Worldwide"]) [gApp showPageId:@"popular"];
}

- (void)toggleFav:(id)sender {
  gCore->toggleFavoriteCurrent();
  [self tick];
}

- (void)volumeChanged:(NSSlider*)sender {
  gCore->setVolume((float)(sender.doubleValue / 100.0));
}

- (void)muteChanged:(NSButton*)sender {
  bool want = sender.state == NSControlStateValueOn;
  if (want != gCore->library().settings.muted) gCore->toggleMute();
}

- (void)soundChanged {
  _soundKey.clear();
  [self tick];
}

- (void)strengthChanged:(NSSlider*)sender {
  wd::Adjustments a = gCore->adjustments();
  float v = (float)(sender.doubleValue / 100.0);
  if (std::fabs(a.reception - v) < 0.001f) return;
  a.reception = v;
  gCore->setAdjustments(a);
}

- (void)originalChanged:(NSButton*)sender {
  gCore->toggleOriginalSound();
  _soundKey.clear();
  [self tick];
}

@end
