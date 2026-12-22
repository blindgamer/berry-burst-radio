// Berry Burst Radio for Mac — Settings.
#import "ui_common.h"

#include "catalog.h"
#include "platform.h"
#include "recorder.h"

@implementation WDSettingsPage {
  NSPopUpButton* _startup;
  NSButton* _announceTitles;
  NSButton* _announceStatus;
  NSPopUpButton* _buffer;
  NSButton* _tuning;
  NSButton* _reconnect;
  NSButton* _checkFavs;
  NSPopUpButton* _country;
  NSPopUpButton* _state;
  NSPopUpButton* _mains;
  NSButton* _hideBroken;
  NSButton* _playableOnly;
  NSButton* _scanInternet;
  NSButton* _scanNow;
  NSTextField* _scanStatus;
  NSPopUpButton* _recWhat;
  NSPopUpButton* _recFormat;
  NSPopUpButton* _recKbps;
  NSButton* _recKeepGoing;
  NSButton* _recSplit;
  NSTextField* _recFolder;
  NSTextField* _footer;
  BOOL _updating;
  NSString* _stateCountry;
  NSUInteger _ticks;
}

static NSTextField* sectionTitle(NSString* t) {
  return WDLabel(t, 15, NSFontWeightSemibold);
}

static NSMenuItem* tagged(NSString* title, NSInteger tag) {
  NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
  it.tag = tag;
  return it;
}

- (void)loadView {
  NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 800, 600)];
  scroll.hasVerticalScroller = YES;
  scroll.autohidesScrollers = YES;
  scroll.drawsBackground = NO;
  SEL changed = @selector(changed:);

  _startup = WDPopup(@"When Berry Burst Radio opens", self, changed);
  [_startup.menu addItem:tagged(@"Show Now Playing with a Resume button", 0)];
  [_startup.menu addItem:tagged(@"Resume the last station automatically", 1)];

  _announceTitles = WDCheckbox(@"Announce song and show titles", self, changed);
  _announceStatus = WDCheckbox(@"Announce connection changes (connecting, reconnecting, station moved)", self, changed);

  _buffer = WDPopup(@"Buffer", self, changed);
  [_buffer.menu addItem:tagged(@"Short (1.5 seconds)", 1500)];
  [_buffer.menu addItem:tagged(@"Normal (3 seconds)", 3000)];
  [_buffer.menu addItem:tagged(@"Long (8 seconds)", 8000)];
  [_buffer.menu addItem:tagged(@"Very long (15 seconds)", 15000)];
  _tuning = WDCheckbox(@"Tuning sounds between stations (with a radio sound chosen)", self, changed);
  _reconnect = WDCheckbox(@"Reconnect automatically, and follow stations that move or are taken over", self, changed);
  _checkFavs = WDCheckbox(@"Check favorites for moved or renamed stations when Berry Burst Radio opens", self, changed);

  _country = WDPopup(@"Country", self, @selector(countryChanged:));
  _state = WDPopup(@"State or region", self, changed);
  _mains = WDPopup(@"Mains power hum", self, changed);
  [_mains.menu addItem:tagged(@"Automatic (from your country)", 0)];
  [_mains.menu addItem:tagged(@"60 Hz (North America and parts of South America and Asia)", 60)];
  [_mains.menu addItem:tagged(@"50 Hz (most of the world)", 50)];
  for (NSPopUpButton* p in @[ _country, _state ]) [p.widthAnchor constraintLessThanOrEqualToConstant:300].active = YES;

  // Recording
  _recWhat = WDPopup(@"Record", self, changed);
  for (int w = 0; w < 3; ++w) [_recWhat.menu addItem:tagged(NS(wd::recordWhatTitle((wd::RecordWhat)w)), w)];
  _recFormat = WDPopup(@"Format", self, changed);
  for (int f = 0; f < 3; ++f) [_recFormat.menu addItem:tagged(NS(wd::recordFormatTitle((wd::RecordFormat)f)), f)];
  _recKbps = WDPopup(@"AAC quality", self, changed);
  for (int k : wd::kAacKbps)
    [_recKbps.menu addItem:tagged([NSString stringWithFormat:@"%d kbps%@", k, k == 96 ? @" (smallest files)" : k == 192 ? @" (best)" : @""], k)];
  _recKeepGoing = WDCheckbox(@"When I change stations, go on recording the new station in a new file", self, changed);
  _recSplit = WDCheckbox(@"Split recordings by song", self, changed);
  _recFolder = WDSecondaryLabel(@"");
  _recFolder.selectable = YES;
  _recFolder.lineBreakMode = NSLineBreakByTruncatingMiddle;
  [_recFolder.widthAnchor constraintLessThanOrEqualToConstant:440].active = YES;
  NSButton* chooseFolder = WDButton(@"Choose Folder\u2026", @"folder.badge.plus", self, @selector(chooseRecordingFolder:));
  NSButton* openFolder = WDButton(@"Open Recordings Folder", @"folder", self, @selector(openRecordingFolder:));
  for (NSButton* b in @[ chooseFolder, openFolder ]) b.controlSize = NSControlSizeRegular;
  NSStackView* folderButtons = WDRow(@[ chooseFolder, openFolder ], 8);
  NSTextField* recHelp = WDWrappingLabel(
      @"Press Record on Now Playing (Command-R) to start and stop. The station's stream exactly as sent is saved "
      @"without any conversion, so Format and AAC quality don't apply to it. Split recordings by song saves each "
      @"song in its own file, named after the song, in a folder for that recording; it goes by the song titles the "
      @"station sends. Record only what you have the right to record.",
      12);
  [recHelp.widthAnchor constraintLessThanOrEqualToConstant:620].active = YES;

  _hideBroken = WDCheckbox(@"Hide stations that fail the directory's checks", self, changed);
  _playableOnly = WDCheckbox(@"Only show stations Berry Burst Radio can play", self, changed);
  _scanInternet = WDCheckbox(@"Scan internet-only stations once a day: add new ones and follow moved streams", self,
                             changed);
  _scanNow = WDButton(@"Scan Internet Streams Now", @"arrow.clockwise", self, @selector(scanNow:));
  _scanNow.controlSize = NSControlSizeRegular;
  _scanStatus = WDWrappingLabel(@"", 12);
  _scanStatus.selectable = YES;
  _scanStatus.accessibilityLabel = @"Internet stream scan";
  [_scanStatus.widthAnchor constraintLessThanOrEqualToConstant:620].active = YES;

  _footer = WDWrappingLabel(@"", 12);
  [_footer.widthAnchor constraintLessThanOrEqualToConstant:620].active = YES;
  NSButton* showData = WDButton(@"Show Favorites Folder in Finder", @"folder", self, @selector(showData:));
  showData.controlSize = NSControlSizeRegular;

  NSGridView* startGrid = [NSGridView gridViewWithViews:@[ @[ WDLabel(@"When Berry Burst Radio opens", 13, NSFontWeightRegular), _startup ] ]];
  NSGridView* bufGrid = [NSGridView gridViewWithViews:@[ @[ WDLabel(@"Buffer", 13, NSFontWeightRegular), _buffer ] ]];
  NSGridView* placeGrid = [NSGridView gridViewWithViews:@[
    @[ WDLabel(@"Country", 13, NSFontWeightRegular), _country ],
    @[ WDLabel(@"State or region", 13, NSFontWeightRegular), _state ],
    @[ WDLabel(@"Mains power hum", 13, NSFontWeightRegular), _mains ],
  ]];
  NSGridView* recGrid = [NSGridView gridViewWithViews:@[
    @[ WDLabel(@"Record", 13, NSFontWeightRegular), _recWhat ],
    @[ WDLabel(@"Format", 13, NSFontWeightRegular), _recFormat ],
    @[ WDLabel(@"AAC quality", 13, NSFontWeightRegular), _recKbps ],
    @[ WDLabel(@"Save recordings in", 13, NSFontWeightRegular), _recFolder ],
  ]];
  for (NSGridView* g in @[ startGrid, bufGrid, placeGrid, recGrid ]) {
    g.rowSpacing = 10;
    g.columnSpacing = 12;
    g.rowAlignment = NSGridRowAlignmentFirstBaseline;
    [g columnAtIndex:0].width = 160;
  }
  NSTextField* placeHelp = WDWrappingLabel(
      @"Near Me lists stations from this place. Old mains-powered radios hum at the power line's frequency, which is 60 Hz in "
      @"North America and 50 Hz in most other countries.",
      12);
  [placeHelp.widthAnchor constraintLessThanOrEqualToConstant:620].active = YES;

  NSStackView* page = WDStack(@[
    WDPageTitle(@"Settings"),
    sectionTitle(@"Starting up"), startGrid,
    sectionTitle(@"Announcements"), _announceTitles, _announceStatus,
    sectionTitle(@"Playback"), bufGrid, _tuning, _reconnect, _checkFavs,
    sectionTitle(@"Recording"), recGrid, folderButtons, _recKeepGoing, _recSplit, recHelp,
    sectionTitle(@"Where you are"), placeGrid, placeHelp,
    sectionTitle(@"Station lists"), _hideBroken, _playableOnly, _scanInternet, _scanNow, _scanStatus,
    _footer, showData
  ],
                              10);
  for (NSView* v in page.arrangedSubviews)
    if ([v isKindOfClass:[NSTextField class]] && ((NSTextField*)v).font.pointSize == 15) [page setCustomSpacing:6 afterView:v];
  for (NSView* v in @[ startGrid, _announceStatus, _checkFavs, recHelp, placeHelp, _scanStatus ]) [page setCustomSpacing:24 afterView:v];
  page.edgeInsets = NSEdgeInsetsMake(20, 24, 24, 24);
  WDFlippedDocument(scroll, page);
  self.view = scroll;
}

// ------------------------------------------------------------------------------------------------
- (void)pageDidAppear {
  const auto& s = gCore->library().settings;
  _updating = YES;
  [_startup selectItemWithTag:s.startup];
  _announceTitles.state = s.announceTitles ? NSControlStateValueOn : NSControlStateValueOff;
  _announceStatus.state = s.announceStatus ? NSControlStateValueOn : NSControlStateValueOff;
  NSInteger buf = s.bufferMs <= 2000 ? 1500 : s.bufferMs <= 5000 ? 3000 : s.bufferMs <= 11000 ? 8000 : 15000;
  [_buffer selectItemWithTag:buf];
  _tuning.state = s.tuningSounds ? NSControlStateValueOn : NSControlStateValueOff;
  _reconnect.state = s.autoReconnect ? NSControlStateValueOn : NSControlStateValueOff;
  _checkFavs.state = s.checkFavoritesAtStart ? NSControlStateValueOn : NSControlStateValueOff;
  [_mains selectItemWithTag:s.mainsHz == 50 || s.mainsHz == 60 ? s.mainsHz : 0];
  _hideBroken.state = s.hideBroken ? NSControlStateValueOn : NSControlStateValueOff;
  _playableOnly.state = s.playableOnly ? NSControlStateValueOn : NSControlStateValueOff;
  _scanInternet.state = s.scanInternetStreams ? NSControlStateValueOn : NSControlStateValueOff;
  [self showScanStatus];
  [_recWhat selectItemWithTag:s.recordWhat];
  [_recFormat selectItemWithTag:s.recordFormat];
  [_recKbps selectItemWithTag:s.recordKbps];
  _recKeepGoing.state = s.recordKeepGoing ? NSControlStateValueOn : NSControlStateValueOff;
  _recSplit.state = s.recordSplitBySong ? NSControlStateValueOn : NSControlStateValueOff;
  [self showRecordingFolder];
  _updating = NO;
  [self fillCountries];
  _footer.stringValue = [NSString stringWithFormat:@"Station directory: radio-browser.info, a free and open list of radio stations "
                                                   @"(server %@), plus %@. Favorites and settings are saved in %@.",
                                                   NS(gCore->directory().serverName()), NS(wd::catalogSummary()),
                                                   NS(gCore->library().path())];
}

- (void)focusFirstControl {
  [self.view.window makeFirstResponder:_startup];
}

- (void)tick {
  if (++_ticks % 8 == 0) [self showScanStatus];  // every two seconds or so
}

- (void)showScanStatus {
  NSString* t = NS(gCore->internetScanStatus());
  if (![_scanStatus.stringValue isEqualToString:t]) _scanStatus.stringValue = t;
}

- (void)scanNow:(id)sender {
  gCore->startInternetScan(true);
  [self showScanStatus];
}

- (void)libraryChanged {
}

- (void)fillCountries {
  NSString* region = NS(wd::platformCountryCode());
  __weak WDSettingsPage* ws = self;
  [[WDFacets shared] countries:^(const std::vector<wd::Facet>& list, NSString* error) {
    WDSettingsPage* s = ws;
    if (!s) return;
    const auto& set = gCore->library().settings;
    NSString* regionName = region;
    for (auto& f : list)
      if (NS(f.code).length && [NS(f.code) isEqualToString:region]) regionName = NS(f.display);
    s->_updating = YES;
    [s->_country removeAllItems];
    [s->_country.menu addItem:[[NSMenuItem alloc]
                                  initWithTitle:regionName.length ? [NSString stringWithFormat:@"Automatic (this Mac's region: %@)", regionName]
                                                                  : @"Automatic (this Mac's region)"
                                         action:nil
                                  keyEquivalent:@""]];
    for (auto& f : list) {
      if (f.code.empty()) continue;
      NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:NS(f.display) action:nil keyEquivalent:@""];
      it.representedObject = NS(f.code);
      [s->_country.menu addItem:it];
    }
    NSInteger idx = set.homeCountry.empty() ? 0 : [s->_country indexOfItemWithRepresentedObject:NS(set.homeCountry)];
    [s->_country selectItemAtIndex:idx >= 0 ? idx : 0];
    s->_updating = NO;
    [s fillStates];
  }];
}

- (void)fillStates {
  NSString* cc = NS(gCore->homeCountry());
  _stateCountry = cc;
  [_state removeAllItems];
  [_state.menu addItem:[[NSMenuItem alloc] initWithTitle:@"Whole country" action:nil keyEquivalent:@""]];
  _state.enabled = NO;
  __weak WDSettingsPage* ws = self;
  [[WDFacets shared] statesFor:cc
                          done:^(const std::vector<wd::Facet>& list, NSString* error) {
                            WDSettingsPage* s = ws;
                            if (!s || ![s->_stateCountry isEqualToString:cc]) return;
                            s->_updating = YES;
                            for (auto& f : list) {
                              NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:NS(f.display.empty() ? f.name : f.display)
                                                                          action:nil
                                                                   keyEquivalent:@""];
                              it.representedObject = NS(f.name);
                              [s->_state.menu addItem:it];
                            }
                            const std::string& want = gCore->library().settings.homeState;
                            NSInteger idx = want.empty() ? 0 : [s->_state indexOfItemWithRepresentedObject:NS(want)];
                            [s->_state selectItemAtIndex:idx >= 0 ? idx : 0];
                            s->_state.enabled = !list.empty();
                            s->_updating = NO;
                          }];
}

// ------------------------------------------------------------------------------------------------
- (void)changed:(id)sender {
  if (_updating) return;
  auto& s = gCore->library().settings;
  s.startup = (int)_startup.selectedItem.tag;
  s.announceTitles = _announceTitles.state == NSControlStateValueOn;
  s.announceStatus = _announceStatus.state == NSControlStateValueOn;
  s.bufferMs = (int)_buffer.selectedItem.tag;
  s.tuningSounds = _tuning.state == NSControlStateValueOn;
  s.autoReconnect = _reconnect.state == NSControlStateValueOn;
  s.checkFavoritesAtStart = _checkFavs.state == NSControlStateValueOn;
  s.mainsHz = (int)_mains.selectedItem.tag;
  s.hideBroken = _hideBroken.state == NSControlStateValueOn;
  s.playableOnly = _playableOnly.state == NSControlStateValueOn;
  s.scanInternetStreams = _scanInternet.state == NSControlStateValueOn;
  s.recordWhat = (int)_recWhat.selectedItem.tag;
  s.recordFormat = (int)_recFormat.selectedItem.tag;
  s.recordKbps = (int)_recKbps.selectedItem.tag;
  s.recordKeepGoing = _recKeepGoing.state == NSControlStateValueOn;
  s.recordSplitBySong = _recSplit.state == NSControlStateValueOn;
  if (sender == _state) s.homeState = STD(_state.selectedItem.representedObject);
  gCore->applySettings();
  gCore->library().save();
}

- (void)countryChanged:(id)sender {
  if (_updating) return;
  auto& s = gCore->library().settings;
  s.homeCountry = STD(_country.selectedItem.representedObject);
  s.homeState.clear();
  gCore->applySettings();
  gCore->library().save();
  [self fillStates];
}

- (void)showRecordingFolder {
  std::string f = gCore->recordingFolder();
  _recFolder.stringValue = NS(f);
  _recFolder.accessibilityLabel = @"Save recordings in";
  _recFolder.toolTip = NS(f);
}

- (void)chooseRecordingFolder:(id)sender {
  NSOpenPanel* p = [NSOpenPanel openPanel];
  p.canChooseDirectories = YES;
  p.canChooseFiles = NO;
  p.canCreateDirectories = YES;
  p.allowsMultipleSelection = NO;
  p.prompt = @"Choose";
  p.message = @"Choose the folder for your recordings.";
  std::string current = gCore->recordingFolder();
  wd::makeDirs(current);
  p.directoryURL = [NSURL fileURLWithPath:NS(current) isDirectory:YES];
  if ([p runModal] != NSModalResponseOK || !p.URL) return;
  std::string chosen = STD(p.URL.path);
  auto& s = gCore->library().settings;
  s.recordFolder = chosen == gCore->defaultRecordingFolder() ? std::string() : chosen;
  gCore->library().save();
  [self showRecordingFolder];
  WDAnnounce([NSString stringWithFormat:@"Recordings will be saved in %@.", NS(gCore->recordingFolderWords(chosen))]);
}

- (void)openRecordingFolder:(id)sender {
  gCore->openRecordingsFolder();
}

- (void)showData:(id)sender {
  NSURL* u = [NSURL fileURLWithPath:NS(gCore->library().path())];
  [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ u ]];
}

@end
