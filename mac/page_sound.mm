// Berry Burst Radio for Mac — Radio Sound: choose a type of radio, a brand and a model; turn its knobs.
#import "ui_common.h"

#include <cmath>

static NSString* signedWords(double v, NSString* less, NSString* more) {
  int n = (int)std::lround(v);
  if (n == 0) return @"Middle";
  return [NSString stringWithFormat:@"%@%d, %@", n > 0 ? @"plus " : @"minus ", std::abs(n), n > 0 ? more : less];
}

@implementation WDSoundPage {
  WDRadioChooser* _chooser;  // Type of radio, Brand, Model
  NSTextField* _radioName;
  NSTextField* _desc;
  NSTextField* _plays;
  NSButton* _original;
  WDKnobSlider* _reception;
  WDKnobSlider* _tone;
  WDKnobSlider* _bass;
  WDKnobSlider* _noise;
  WDKnobSlider* _drive;
  NSTextField* _receptionHint;
  NSTextField* _toneHint;
  NSTextField* _bassHint;
  NSTextField* _noiseHint;
  NSTextField* _driveHint;
  NSPopUpButton* _room;
  NSPopUpButton* _battery;
  NSButton* _reset;
  NSArray<NSControl*>* _knobControls;
  BOOL _updating;
  std::string _shownKey;
}

- (WDKnobSlider*)knob:(NSString*)name min:(double)min max:(double)max step:(double)step {
  WDKnobSlider* s = WDSlider(name, min, max, self, @selector(knobChanged:));
  s.step = step;
  s.continuous = YES;
  [s.widthAnchor constraintEqualToConstant:260].active = YES;
  return s;
}

- (void)loadView {
  NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 800, 600)];
  scroll.hasVerticalScroller = YES;
  scroll.autohidesScrollers = YES;
  scroll.drawsBackground = NO;

  NSTextField* title = WDPageTitle(@"Radio Sound");
  NSTextField* subtitle =
      WDWrappingLabel(@"Make any station sound like a real radio. Choose a type of radio, a brand and a model: the station plays "
                      @"through that radio the moment you choose.",
                      13);
  [subtitle.widthAnchor constraintLessThanOrEqualToConstant:620].active = YES;

  __weak WDSoundPage* weakSelf = self;
  _chooser = [WDRadioChooser new];
  _chooser.onChange = ^{
    [weakSelf soundChanged];
  };
  NSStackView* lists = WDStack([_chooser rowsWithLabelWidth:110 modelRowExtra:nil], 8);

  _radioName = WDLabel(@"", 17, NSFontWeightSemibold);
  _desc = WDWrappingLabel(@"", 13);
  _desc.textColor = NSColor.labelColor;
  _plays = WDSecondaryLabel(@"");
  _original = WDCheckbox(@"Original Sound (hear the station as broadcast, to compare)", self, @selector(originalChanged:));
  NSView* card = WDCard(WDStack(@[ _radioName, _desc, _plays, _original ], 8));

  _reception = [self knob:@"Signal strength" min:0 max:100 step:5];
  _reception.describe = ^NSString*(double v) {
    return WDSignalStrengthWords(v);
  };
  _tone = [self knob:@"Tone" min:-100 max:100 step:10];
  _tone.describe = ^NSString*(double v) {
    return signedWords(v, @"darker", @"brighter");
  };
  _bass = [self knob:@"Bass" min:-100 max:100 step:10];
  _bass.describe = ^NSString*(double v) {
    return signedWords(v, @"less bass", @"more bass");
  };
  _noise = [self knob:@"Static" min:-100 max:100 step:10];
  _noise.describe = ^NSString*(double v) {
    return signedWords(v, @"less static", @"more static");
  };
  _drive = [self knob:@"Drive" min:-100 max:100 step:10];
  _drive.describe = ^NSString*(double v) {
    return signedWords(v, @"cleaner", @"more overdriven");
  };
  _receptionHint = WDSecondaryLabel(@"");
  _toneHint = WDSecondaryLabel(@"");
  _bassHint = WDSecondaryLabel(@"");
  _noiseHint = WDSecondaryLabel(@"");
  _driveHint = WDSecondaryLabel(@"");
  for (NSTextField* h in @[ _receptionHint, _toneHint, _bassHint, _noiseHint, _driveHint ]) h.accessibilityElement = NO;

  _room = WDPopup(@"Room", self, @selector(knobChanged:));
  _battery = WDPopup(@"Battery", self, @selector(knobChanged:));
  NSArray* batteries = @[ @"Fresh", @"Low", @"Nearly dead" ];
  for (NSUInteger i = 0; i < batteries.count; ++i) {
    NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:batteries[i] action:nil keyEquivalent:@""];
    it.tag = (NSInteger)i;
    [_battery.menu addItem:it];
  }
  _reset = WDButton(@"Reset to Factory Sound", @"arrow.uturn.backward", self, @selector(resetKnobs:));
  _reset.controlSize = NSControlSizeRegular;

  NSGridView* grid = [NSGridView gridViewWithViews:@[
    @[ WDLabel(@"Signal strength", 13, NSFontWeightRegular), _reception, _receptionHint ],
    @[ WDLabel(@"Tone", 13, NSFontWeightRegular), _tone, _toneHint ],
    @[ WDLabel(@"Bass", 13, NSFontWeightRegular), _bass, _bassHint ],
    @[ WDLabel(@"Static", 13, NSFontWeightRegular), _noise, _noiseHint ],
    @[ WDLabel(@"Drive", 13, NSFontWeightRegular), _drive, _driveHint ],
    @[ WDLabel(@"Room", 13, NSFontWeightRegular), _room, [NSGridCell emptyContentView] ],
    @[ WDLabel(@"Battery", 13, NSFontWeightRegular), _battery, [NSGridCell emptyContentView] ],
  ]];
  grid.rowSpacing = 12;
  grid.columnSpacing = 14;
  grid.rowAlignment = NSGridRowAlignmentFirstBaseline;
  [grid columnAtIndex:0].width = 110;
  _knobControls = @[ _reception, _tone, _bass, _noise, _drive, _room, _reset ];

  NSTextField* knobsTitle = WDLabel(@"Knobs", 17, NSFontWeightSemibold);
  NSTextField* knobsHelp =
      WDWrappingLabel(@"The knobs are remembered for each radio. Signal strength sets how strong the station comes in; weaker "
                      @"signals bring static, fading and, on FM, a switch to mono. It is also on Now Playing.",
                      13);
  [knobsHelp.widthAnchor constraintLessThanOrEqualToConstant:620].active = YES;

  NSStackView* page = WDStack(@[ title, subtitle, lists, card, knobsTitle, knobsHelp, grid, _reset ], 14);
  [page setCustomSpacing:4 afterView:title];
  [page setCustomSpacing:18 afterView:card];
  [page setCustomSpacing:4 afterView:knobsTitle];
  [page setCustomSpacing:18 afterView:grid];
  page.edgeInsets = NSEdgeInsetsMake(20, 24, 24, 24);
  WDFlippedDocument(scroll, page);
  for (NSView* v in @[ card ]) [v.trailingAnchor constraintEqualToAnchor:page.trailingAnchor constant:-24].active = YES;
  self.view = scroll;
}

// ------------------------------------------------------------------------------------------------
- (void)pageDidAppear {
  _shownKey.clear();
  [self tick];
}

- (void)focusFirstControl {
  [self.view.window makeFirstResponder:_chooser.typePopup];
}

- (void)soundChanged {
  _shownKey.clear();
  [self tick];
}

- (void)libraryChanged {
}

- (void)tick {
  if (!gCore) return;
  [_chooser sync];
  // (the knobs are re-read in pageDidAppear: Signal strength can change on Now Playing meanwhile)
  const auto& set = gCore->library().settings;
  std::string key = set.profileId + (set.bypass ? "|b" : "|r");
  if (key == _shownKey) return;
  _shownKey = key;
  [self refreshDetails];
}

- (void)refreshDetails {
  const auto& set = gCore->library().settings;
  const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
  bool original = !p || p->id == wd::kOriginalProfileId;
  _radioName.stringValue = original ? @"Original Sound" : WDRadioTitle(*p);
  _desc.stringValue = original ? @"Each station plays exactly as it is broadcast, with no radio in between." : NS(p->description);
  _plays.stringValue = original ? @""
                                : [WDPlaysLine(*p) stringByAppendingString:p->batteryPowered ? @" Runs on batteries." : @""];
  _plays.hidden = original;
  _original.state = set.bypass ? NSControlStateValueOn : NSControlStateValueOff;
  _original.enabled = !original;

  // Room popup: the radio's usual room first
  [_room removeAllItems];
  NSString* usual = p ? NS(wd::roomName(p->defaultRoom)) : @"No room";
  NSMenuItem* first = [[NSMenuItem alloc] initWithTitle:[NSString stringWithFormat:@"Usual for this radio (%@)", usual]
                                                 action:nil
                                          keyEquivalent:@""];
  first.tag = -1;
  [_room.menu addItem:first];
  for (int r = 0; r < (int)wd::Room::Count; ++r) {
    NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:NS(wd::roomName((wd::Room)r)) action:nil keyEquivalent:@""];
    it.tag = r;
    [_room.menu addItem:it];
  }

  wd::Adjustments a = gCore->adjustments();
  _updating = YES;
  _reception.doubleValue = a.reception * 100.0;
  _tone.doubleValue = a.tone * 100.0;
  _bass.doubleValue = a.bass * 100.0;
  _noise.doubleValue = a.noise * 100.0;
  _drive.doubleValue = a.drive * 100.0;
  [_room selectItemWithTag:a.room];
  [_battery selectItemWithTag:a.battery];
  _updating = NO;
  for (NSControl* c in _knobControls) c.enabled = !original;
  _battery.enabled = !original && p && p->batteryPowered;
  [self updateHints];
}

- (void)updateHints {
  _receptionHint.stringValue = WDSignalStrengthWords(_reception.doubleValue);
  _toneHint.stringValue = signedWords(_tone.doubleValue, @"darker", @"brighter");
  _bassHint.stringValue = signedWords(_bass.doubleValue, @"less bass", @"more bass");
  _noiseHint.stringValue = signedWords(_noise.doubleValue, @"less static", @"more static");
  _driveHint.stringValue = signedWords(_drive.doubleValue, @"cleaner", @"more overdriven");
}

// ------------------------------------------------------------------------------------------------
- (void)knobChanged:(id)sender {
  if (_updating) return;
  wd::Adjustments a = gCore->adjustments();
  a.reception = (float)(_reception.doubleValue / 100.0);
  a.tone = (float)(_tone.doubleValue / 100.0);
  a.bass = (float)(_bass.doubleValue / 100.0);
  a.noise = (float)(_noise.doubleValue / 100.0);
  a.drive = (float)(_drive.doubleValue / 100.0);
  a.room = (int)_room.selectedItem.tag;
  a.battery = (int)std::max<NSInteger>(0, _battery.selectedItem.tag);
  gCore->setAdjustments(a);
  [self updateHints];
}

- (void)resetKnobs:(id)sender {
  gCore->resetAdjustments();
  _shownKey.clear();
  [self tick];
  WDAnnounce(@"Factory sound restored.");
}

- (void)originalChanged:(id)sender {
  gCore->toggleOriginalSound();
  _shownKey.clear();
  [self tick];
}

@end
