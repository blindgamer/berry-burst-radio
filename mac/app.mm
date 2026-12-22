// Berry Burst Radio for Mac — application, window, sidebar, player bar, menus, media keys.
#import <MediaPlayer/MediaPlayer.h>

#import "ui_common.h"

#include <cstdio>
#include <cstring>

#include "selftest.h"

wd::AppCore* gCore = nullptr;
WDAppDelegate* gApp = nil;

// ---- sidebar items ----
@interface WDSidebarItem : NSObject
@property(copy) NSString* pageId;  // nil for a group heading
@property(copy) NSString* title;
@property(copy) NSString* symbol;
@property(strong) NSMutableArray<WDSidebarItem*>* children;
@end
@implementation WDSidebarItem
@end

static NSString* symbolFor(NSString* pageId) {
  NSDictionary* m = @{
    @"now" : @"play.circle",
    @"favorites" : @"heart",
    @"recent" : @"clock",
    @"search" : @"magnifyingglass",
    @"popular" : @"flame",
    @"trending" : @"chart.line.uptrend.xyaxis",
    @"near" : @"location",
    @"hd" : @"dot.radiowaves.left.and.right",
    @"internet" : @"network",
    @"countries" : @"globe",
    @"genres" : @"music.note.list",
    @"languages" : @"character.bubble",
    @"sound" : @"radio",
    @"settings" : @"gearshape",
  };
  return m[pageId] ?: @"circle";
}

// Table view whose Return key plays and Delete key removes (forwarded to the page).
@interface WDPlayerBar : NSVisualEffectView
@property(strong) NSButton *prevButton, *playButton, *stopButton, *nextButton, *favButton, *muteButton;
@property(strong) NSTextField *stationLabel, *titleLabel;
@property(strong) WDKnobSlider* volume;
@property(strong) NSImageView* logo;
@end
@implementation WDPlayerBar
@end

// ------------------------------------------------------------------------------------------------
// Add Station by Address: a stream the lists don't have, such as the listener's own internet radio station.
// The dialog stays open while the stream is checked, and when it can't be reached (pressing Add Station again
// with the same address adds it anyway).
@interface WDAddStationDialog : NSObject
- (void)run;
@end

@implementation WDAddStationDialog {
  NSAlert* _alert;
  NSTextField* _address;
  NSTextField* _name;
  NSButton* _playNow;
  NSTextField* _status;
  BOOL _checking, _closed;
  std::string _failedAddress;  // the address that last didn't answer
  wd::Station _failedStation;  // what would be added anyway
}

- (void)run {
  _alert = [NSAlert new];
  _alert.messageText = @"Add Station by Address";
  _alert.informativeText = @"Type or paste the address of an internet radio stream, such as your own station. "
                           @"Berry Burst Radio checks that it plays, then adds it to Favorites.";
  NSTextField* addrLabel = WDLabel(@"Stream address:", 13, NSFontWeightRegular);
  _address = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 380, 24)];
  _address.placeholderString = @"http://radio.example.com:8000/live";
  _address.accessibilityLabel = @"Stream address";
  NSTextField* nameLabel = WDLabel(@"Name (optional):", 13, NSFontWeightRegular);
  _name = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 380, 24)];
  _name.placeholderString = @"The station's own name is used if you leave this empty";
  _name.accessibilityLabel = @"Name, optional";
  _playNow = WDCheckbox(@"Play it now", nil, nil);
  _playNow.state = NSControlStateValueOn;
  _status = WDWrappingLabel(@"", 12);
  _status.textColor = NSColor.secondaryLabelColor;
  for (NSTextField* f in @[ _address, _name ]) [f.widthAnchor constraintEqualToConstant:380].active = YES;
  NSStackView* v = WDStack(@[ addrLabel, _address, nameLabel, _name, _playNow, _status ], 6);
  [v setCustomSpacing:12 afterView:_address];
  [v setCustomSpacing:12 afterView:_name];
  [_status.widthAnchor constraintEqualToConstant:380].active = YES;
  v.frame = NSMakeRect(0, 0, 380, 190);
  _alert.accessoryView = v;
  [_alert addButtonWithTitle:@"Add Station"];
  [_alert addButtonWithTitle:@"Cancel"];
  NSButton* add = _alert.buttons[0];
  add.target = self;  // checks first; the dialog closes only once the station is added
  add.action = @selector(add:);
  _alert.window.initialFirstResponder = _address;
  [_alert layout];
  [_alert runModal];
  _closed = YES;
}

- (void)setStatus:(NSString*)text {
  _status.stringValue = text;
  [_alert layout];
  WDAnnounce(text);
}

- (void)finish {
  _closed = YES;
  [NSApp stopModalWithCode:NSAlertFirstButtonReturn];
  // stopModal from a callback takes effect with the next event: send one
  [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                     timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0]
           atStart:NO];
}

- (void)add:(id)sender {
  if (_checking || _closed) return;
  std::string typed = STD(_address.stringValue), name = STD(_name.stringValue);
  bool play = _playNow.state == NSControlStateValueOn;
  if (!_failedAddress.empty() && typed == _failedAddress) {  // pressed again: add it anyway
    wd::Station st = _failedStation;
    if (!name.empty()) st.name = wd::cleanText(name);
    [self finish];
    gCore->addStationByAddress(st, play);
    return;
  }
  _checking = YES;
  [self setStatus:@"Checking the stream\u2026"];
  WDAddStationDialog* me = self;
  gCore->checkStreamAddress(typed, name, [me, typed, play](const wd::AppCore::AddressCheck& r) {
    [me checked:r typed:typed play:play];
  });
}

- (void)checked:(const wd::AppCore::AddressCheck&)r typed:(const std::string&)typed play:(bool)play {
  _checking = NO;
  if (_closed) return;
  if (r.ok) {
    [self finish];
    gCore->addStationByAddress(r.station, play);
    return;
  }
  if (r.station.empty()) {  // not an address at all
    [self setStatus:NS(r.error)];
    [_alert.window makeFirstResponder:_address];
    return;
  }
  _failedAddress = typed;
  _failedStation = r.station;
  [self setStatus:[NSString stringWithFormat:@"%@ Check the address, or press Add Station again to add it anyway.",
                                             NS(r.error)]];
}
@end

@implementation WDAppDelegate {
  NSWindow* _window;
  NSSplitViewController* _split;
  NSOutlineView* _sidebar;
  NSMutableArray<WDSidebarItem*>* _groups;
  NSView* _content;
  NSView* _pageHost;
  WDPlayerBar* _bar;
  NSMutableDictionary<NSString*, NSViewController<WDPage>*>* _pages;
  NSString* _currentPageId;
  NSTimer* _timer;
  uint64_t _libVersion;
  NSMenu* _soundMenu;
  NSWindow* _helpWindow;
  std::string _lastStationKeyForBar;
  std::string _lastNowInfo;
  BOOL _suppressSidebarAction;
}

- (void)applicationDidFinishLaunching:(NSNotification*)n {
  gApp = self;
  gCore = new wd::AppCore();
  std::string err;
  gCore->start(
      [](std::function<void()> fn) {
        auto f = std::make_shared<std::function<void()>>(std::move(fn));
        dispatch_async(dispatch_get_main_queue(), ^{
          if (gCore) (*f)();
        });
      },
      err);
  _pages = [NSMutableDictionary new];
  WDInstallTabNavigation();
  [self buildMenus];
  [self buildWindow];
  [self setupMediaKeys];
  _timer = [NSTimer timerWithTimeInterval:0.25 target:self selector:@selector(tick:) userInfo:nil repeats:YES];
  [[NSRunLoop mainRunLoop] addTimer:_timer forMode:NSRunLoopCommonModes];
  if (getenv("WD_SMOKE_TEST")) {
    [self runSmokeTest];
    return;
  }
  // Accessibility check (tools/ax_check.swift): shows one page behind every other window without taking the
  // keyboard, so the check can read the window the way VoiceOver and other screen readers do.
  if (const char* page = getenv("WD_AX_TEST")) {
    gQuietAnnouncements = true;
    [self showPageId:NS(page) focus:YES];
    [_window orderBack:nil];
    [_window makeKeyWindow];  // keys sent to the app by the check go to this window
    return;
  }
  [self showPageId:@"now"];
  [_window makeKeyAndOrderFront:nil];
  [NSApp activateIgnoringOtherApps:YES];
}

// Test run without showing anything: builds every page, lets the lists load, then quits.
- (void)runSmokeTest {
  gQuietAnnouncements = true;
  for (auto& p : wd::pages()) [self showPageId:NS(p.id) focus:YES];
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(8 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    for (auto& p : wd::pages()) {
      [self showPageId:NS(p.id) focus:YES];
      [[self currentPage] tick];
      NSView* v = [self currentPage].view;
      printf("page %-10s ok, %d views; %s\n", p.id, (int)[self countViews:v], [self keyboardReport].UTF8String);
      if (const char* dir = getenv("WD_SMOKE_SNAPSHOTS")) [self snapshot:v to:[NSString stringWithFormat:@"%s/%s.png", dir, p.id]];
    }
    printf("%s\n", [self dialogKeyboardReport].UTF8String);
    [self showPageId:@"now" focus:YES];
    [self smokeTestSoundMenus];
    printf("smoke test finished\n");
    fflush(stdout);
    [NSApp terminate:nil];
  });
}

// Test runs only: saves a picture of a page, to check layouts without showing the window.
- (void)snapshot:(NSView*)v to:(NSString*)path {
  NSView* target = _window.contentView;
  [target layoutSubtreeIfNeeded];
  NSRect b = target.bounds;
  NSBitmapImageRep* rep = [target bitmapImageRepForCachingDisplayInRect:b];
  if (!rep) return;
  NSGraphicsContext* ctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext.currentContext = ctx;
  [_window.effectiveAppearance performAsCurrentDrawingAppearance:^{
    [NSColor.windowBackgroundColor setFill];
    NSRectFill(b);
  }];
  [NSGraphicsContext restoreGraphicsState];
  [target displayRectIgnoringOpacity:b inContext:ctx];
  [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:path atomically:YES];
}

static NSPopUpButton* findPopup(NSView* v, NSString* label) {
  if ([v isKindOfClass:[NSPopUpButton class]] && [v.accessibilityLabel isEqualToString:label]) return (NSPopUpButton*)v;
  for (NSView* c in v.subviews)
    if (NSPopUpButton* f = findPopup(c, label)) return f;
  return nil;
}

static WDKnobSlider* findKnob(NSView* v, NSString* label) {
  if ([v isKindOfClass:[WDKnobSlider class]] && [v.accessibilityLabel isEqualToString:label]) return (WDKnobSlider*)v;
  for (NSView* c in v.subviews)
    if (WDKnobSlider* f = findKnob(c, label)) return f;
  return nil;
}

// Works the Now Playing Type of radio, Brand and Model menus the way a person would, then puts the sound back.
- (void)smokeTestSoundMenus {
  auto& set = gCore->library().settings;
  std::string savedProfile = set.profileId;
  bool savedBypass = set.bypass;
  NSView* root = [self currentPage].view;
  NSPopUpButton* type = findPopup(root, @"Type of radio");
  NSPopUpButton* brand = findPopup(root, @"Brand");
  NSPopUpButton* model = findPopup(root, @"Model");
  if (!type || !brand || !model) {
    printf("sound menus: PROBLEM, menus not found\n");
    return;
  }
  __block int problems = 0;
  int brands = 0, models = 0;
  auto choose = ^(NSPopUpButton* b, NSInteger i) {
    [b selectItemAtIndex:i];
    [b sendAction:b.action to:b.target];
  };
  auto problem = ^(std::string what) {
    ++problems;
    if (problems <= 12) printf("sound menus: PROBLEM, %s\n", what.c_str());
  };
  for (NSInteger t = 0; t < type.numberOfItems; ++t) {
    choose(type, t);
    std::string wantType = STD(type.itemArray[(NSUInteger)t].representedObject);
    const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
    if (!p || p->categoryId != wantType || set.bypass) problem("type " + wantType + " did not switch");
    for (NSInteger b = 0; b < brand.numberOfItems; ++b) {
      choose(brand, b);
      ++brands;
      std::string wantBrand = STD(brand.itemArray[(NSUInteger)b].representedObject);
      p = wd::findProfile(set.profileId);
      if (!p || p->categoryId != wantType || wd::brandLabel(*p) != wantBrand) problem("brand " + wantBrand + " did not switch");
      for (NSMenuItem* it in model.itemArray) {
        const wd::RadioProfileInfo* r = wd::findProfile(STD(it.representedObject));
        if (!r || r->categoryId != wantType || wd::brandLabel(*r) != wantBrand) problem(STD(it.title) + " listed under " + wantBrand);
      }
      if (!model.selectedItem || STD(model.selectedItem.representedObject) != set.profileId)
        problem("Model menu does not show the playing radio for " + wantBrand);
      models += (int)model.numberOfItems;
      choose(model, model.numberOfItems - 1);  // the last model plays and is remembered for this brand
      if (set.profileId != STD(model.selectedItem.representedObject)) problem("choosing " + STD(model.selectedItem.title) + " did not switch");
    }
  }
  // memory: a brand comes back to its last model, a type to its last radio
  for (NSInteger t = 0; t < type.numberOfItems && type.numberOfItems > 2; ++t) {
    choose(type, t);
    if (brand.numberOfItems < 2) continue;
    choose(brand, 0);
    if (model.numberOfItems < 2) continue;
    choose(model, 1);
    std::string remembered = set.profileId;
    choose(brand, 1);
    choose(brand, 0);
    if (set.profileId != remembered) problem("brand did not remember its model");
    choose(type, (t + 1) % type.numberOfItems);
    choose(type, t);
    if (set.profileId != remembered) problem("type did not remember its radio");
    break;
  }
  // The keyboard, as a screen reader user works the menus: Tab goes Type of radio, Brand, Model (Shift-Tab back);
  // the arrows, Home, End and typed letters choose at once and switch the sound.
  auto key = ^(NSView* target, unichar k, unsigned short code) {
    [self->_window makeFirstResponder:target];
    [self pressKey:k code:code shift:NO in:self->_window];
  };
  auto plays = ^bool(NSPopUpButton* b, bool isType) {
    NSString* want = b.selectedItem.representedObject;
    const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
    return p && want && (isType ? p->categoryId == STD(want) : p->id == STD(want));
  };
  [_window makeFirstResponder:type];
  if (_window.firstResponder != type) problem("the Type of radio menu cannot take the keyboard focus");
  [self pressKey:NSTabCharacter code:48 shift:NO in:_window];
  if (_window.firstResponder != brand) problem("Tab from Type of radio does not go to Brand");
  [self pressKey:NSTabCharacter code:48 shift:NO in:_window];
  if (_window.firstResponder != model) problem("Tab from Brand does not go to Model");
  [self pressKey:NSBackTabCharacter code:48 shift:YES in:_window];
  if (_window.firstResponder != brand) problem("Shift-Tab from Model does not go back to Brand");
  key(type, NSHomeFunctionKey, 115);
  if (type.indexOfSelectedItem != 0) problem("Home in Type of radio does not go to the first type");
  key(type, NSDownArrowFunctionKey, 125);
  if (type.indexOfSelectedItem != 1 || !plays(type, true)) problem("Down arrow in Type of radio does not switch the type");
  key(type, NSEndFunctionKey, 119);
  if (type.indexOfSelectedItem != type.numberOfItems - 1 || !plays(type, true)) problem("End in Type of radio does not switch");
  key(type, 'c', 8);
  if (![type.titleOfSelectedItem.lowercaseString hasPrefix:@"c"] || !plays(type, true)) problem("typing c in Type of radio does not find a type");
  NSInteger m0 = model.indexOfSelectedItem;
  BOOL up = model.numberOfItems > 1 && m0 == model.numberOfItems - 1;
  key(model, up ? NSUpArrowFunctionKey : NSDownArrowFunctionKey, up ? 126 : 125);
  if (model.numberOfItems > 1 && (model.indexOfSelectedItem == m0 || !plays(model, false))) problem("an arrow key in Model does not switch the radio");

  // Signal strength on Now Playing sets the playing radio's Reception knob (its own setting is put back after)
  WDKnobSlider* strength = findKnob(root, @"Signal strength");
  if (!strength) {
    problem("Signal strength slider not found");
  } else {
    [[self currentPage] tick];
    wd::Adjustments was = gCore->adjustments();
    double target = was.reception > 0.5f ? 35 : 90;
    [strength setValueAndNotify:target];
    if (std::fabs(gCore->adjustments().reception - target / 100.0) > 0.01) problem("Signal strength did not change reception");
    if (!strength.enabled) problem("Signal strength is off while a radio plays");
    gCore->setAdjustments(was);
  }
  gCore->selectProfile(savedProfile);
  set.bypass = savedBypass;
  gCore->applySettings();
  [[self currentPage] tick];
  printf("sound menus: %d types, %d brands, %d models, signal strength works, %s\n", (int)type.numberOfItems, brands, models,
         problems ? "PROBLEMS FOUND" : "all switch at once, ok");
}

- (NSInteger)countViews:(NSView*)v {
  NSInteger n = 1;
  for (NSView* c in v.subviews) n += [self countViews:c];
  return n;
}

// Test runs: Tab and Shift-Tab must reach every enabled control on screen (the sidebar, the page and the player
// bar), whatever the Mac's Keyboard navigation setting. Rows inside a list are the list's own business.
- (void)collectControls:(NSView*)v into:(NSMutableArray<NSView*>*)out {
  if (v.isHiddenOrHasHiddenAncestor || NSIsEmptyRect(v.frame)) return;
  BOOL control = NO;
  if ([v isKindOfClass:[NSTableView class]]) control = YES;
  else if ([v isKindOfClass:[NSButton class]] || [v isKindOfClass:[NSSlider class]]) control = ((NSControl*)v).isEnabled;
  else if ([v isKindOfClass:[NSTextField class]]) control = ((NSTextField*)v).isEditable && ((NSTextField*)v).isEnabled;
  if (control) [out addObject:v];
  // a list's rows, and a search field's own magnifier and clear buttons, belong to it
  if ([v isKindOfClass:[NSTableView class]] || [v isKindOfClass:[NSTextField class]]) return;
  for (NSView* c in v.subviews) [self collectControls:c into:out];
}

// Test runs: a key press sent through the window the way the keyboard sends it (to the focused control first).
- (void)pressKey:(unichar)ch code:(unsigned short)code shift:(BOOL)shift in:(NSWindow*)w {
  NSString* s = [NSString stringWithCharacters:&ch length:1];
  NSEventModifierFlags f = shift ? NSEventModifierFlagShift : 0;
  if (ch >= 0xF700) f |= NSEventModifierFlagFunction;  // arrows, Home, End, Page Up and Page Down
  NSEvent* e = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:f timestamp:0
                            windowNumber:w.windowNumber context:nil characters:s charactersIgnoringModifiers:s
                               isARepeat:NO keyCode:code];
  [w sendEvent:e];
}

// The control that has the keyboard focus (a search field being typed in, rather than its field editor).
static NSView* WDFocusedControl(NSWindow* w) {
  NSResponder* r = w.firstResponder;
  if ([r isKindOfClass:[NSText class]] && ((NSText*)r).isFieldEditor && [(id)((NSText*)r).delegate isKindOfClass:[NSView class]])
    return (NSView*)((NSText*)r).delegate;
  return [r isKindOfClass:[NSView class]] ? (NSView*)r : nil;
}

// Test runs: real Tab and Shift-Tab presses, sent through the window, must reach every enabled control on screen
// (the sidebar, the page and the player bar) and come round again, whatever the Mac's Keyboard navigation setting.
// Rows inside a list are the list's own business.
- (NSString*)keyboardReport {
  [_window.contentView layoutSubtreeIfNeeded];  // as on screen, before anyone can press a key
  NSMutableArray<NSView*>* controls = [NSMutableArray array];
  [self collectControls:_window.contentView into:controls];
  NSMutableArray<NSString*>* problems = [NSMutableArray array];
  int closed = 0;
  for (int pass = 0; pass < 2; ++pass) {  // Tab, then Shift-Tab, each from the sidebar
    BOOL back = pass == 1;
    [_window makeFirstResponder:_sidebar];
    NSHashTable<NSView*>* seen = [NSHashTable weakObjectsHashTable];
    NSMutableArray<NSString*>* order = [NSMutableArray array];
    for (NSUInteger i = 0; i < controls.count * 2 + 10; ++i) {
      [self pressKey:back ? NSBackTabCharacter : NSTabCharacter code:48 shift:back in:_window];
      NSView* f = WDFocusedControl(_window);
      NSResponder* r = _window.firstResponder;
      NSString* name = f.accessibilityLabel.length ? f.accessibilityLabel
                       : [f respondsToSelector:@selector(title)] ? [(NSButton*)f title] : @"";
      [order addObject:[NSString stringWithFormat:@"%@ \"%@\"", NSStringFromClass(r.class), name]];
      if (f == _sidebar) {
        ++closed;
        break;
      }
      if (f) [seen addObject:f];
    }
    if (getenv("WD_SMOKE_TAB_ORDER")) printf("  %s: %s\n", back ? "Shift-Tab" : "Tab", [order componentsJoinedByString:@" > "].UTF8String);
    for (NSView* c in controls) {
      if (c == _sidebar || [seen containsObject:c]) continue;
      NSString* name = c.accessibilityLabel.length ? c.accessibilityLabel
                       : [c respondsToSelector:@selector(title)] ? [(NSButton*)c title] : @"";
      [problems addObject:[NSString stringWithFormat:@"%@ misses %@ \"%@\"", back ? @"Shift-Tab" : @"Tab",
                                                     NSStringFromClass(c.class), name]];
    }
  }
  if (closed < 2) [problems addObject:@"Tab does not come round to the sidebar again"];
  if (problems.count == 0) return [NSString stringWithFormat:@"Tab and Shift-Tab reach all %d controls", (int)controls.count];
  return [@"PROBLEM: " stringByAppendingString:[problems componentsJoinedByString:@"; "]];
}

// Test runs: Tab moves between a dialog's buttons too (the Clear History question, never shown).
- (NSString*)dialogKeyboardReport {
  NSAlert* a = [NSAlert new];
  a.messageText = @"Clear Recently Played?";
  [a addButtonWithTitle:@"Clear History"];
  [a addButtonWithTitle:@"Cancel"];
  if (!WDAlertKeyboardHookInstalled()) return @"PROBLEM: alerts are not set up for the keyboard as they are shown";
  WDMakeAlertButtonsFocusable(a);  // what showing it does first
  NSWindow* w = a.window;
  NSButton* first = a.buttons[0];
  NSButton* second = a.buttons[1];
  [w makeFirstResponder:first];
  if (w.firstResponder != first) return @"PROBLEM: a dialog button cannot take the keyboard focus";
  [self pressKey:NSTabCharacter code:48 shift:NO in:w];
  if (w.firstResponder != second) return @"PROBLEM: Tab does not move between a dialog's buttons";
  [self pressKey:NSBackTabCharacter code:48 shift:YES in:w];
  if (w.firstResponder != first) return @"PROBLEM: Shift-Tab does not move back between a dialog's buttons";
  return @"dialog: Tab and Shift-Tab move between its buttons, ok";
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)app {
  return YES;
}

- (void)applicationWillTerminate:(NSNotification*)n {
  [_timer invalidate];
  if (gCore) {
    gCore->library().settings.windowFrame = STD(NSStringFromRect(_window.frame));
    gCore->shutdown();
  }
}

// ------------------------------------------------------------------------------------------------
#pragma mark Window

- (void)buildWindow {
  NSRect frame = NSMakeRect(0, 0, 1060, 720);
  std::string saved = gCore->library().settings.windowFrame;
  _window = [[NSWindow alloc] initWithContentRect:frame
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable |
                                                  NSWindowStyleMaskFullSizeContentView
                                          backing:NSBackingStoreBuffered
                                            defer:NO];
  _window.title = @"Berry Burst Radio";
  // Tab order follows the controls on screen, and is worked out again whenever a page is swapped in.
  _window.autorecalculatesKeyViewLoop = YES;
  _window.minSize = NSMakeSize(860, 580);
  _window.delegate = self;
  _window.titlebarAppearsTransparent = NO;
  if (!saved.empty()) {
    NSRect r = NSRectFromString(NS(saved));
    if (r.size.width >= 860 && r.size.height >= 580) [_window setFrame:r display:NO];
    else [_window center];
  } else {
    [_window center];
  }

  // Sidebar
  _groups = [NSMutableArray new];
  NSMutableDictionary* byGroup = [NSMutableDictionary new];
  for (auto& p : wd::pages()) {
    NSString* g = NS(p.group);
    WDSidebarItem* group = byGroup[g];
    if (!group) {
      group = [WDSidebarItem new];
      group.title = g;
      group.children = [NSMutableArray new];
      byGroup[g] = group;
      [_groups addObject:group];
    }
    WDSidebarItem* it = [WDSidebarItem new];
    it.pageId = NS(p.id);
    it.title = NS(p.title);
    it.symbol = symbolFor(it.pageId);
    [group.children addObject:it];
  }
  _sidebar = [[NSOutlineView alloc] initWithFrame:NSZeroRect];
  NSTableColumn* col = [[NSTableColumn alloc] initWithIdentifier:@"main"];
  [_sidebar addTableColumn:col];
  _sidebar.outlineTableColumn = col;
  _sidebar.headerView = nil;
  _sidebar.dataSource = self;
  _sidebar.delegate = self;
  _sidebar.floatsGroupRows = NO;
  _sidebar.rowSizeStyle = NSTableViewRowSizeStyleMedium;
  if (@available(macOS 11.0, *)) _sidebar.style = NSTableViewStyleSourceList;
  else _sidebar.selectionHighlightStyle = NSTableViewSelectionHighlightStyleSourceList;
  _sidebar.accessibilityLabel = @"Sections";
  NSScrollView* sideScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
  sideScroll.documentView = _sidebar;
  sideScroll.drawsBackground = NO;
  sideScroll.hasVerticalScroller = YES;
  [_sidebar reloadData];
  for (WDSidebarItem* g in _groups) [_sidebar expandItem:g];

  NSViewController* sideVC = [NSViewController new];
  sideVC.view = sideScroll;
  NSViewController* contentVC = [NSViewController new];
  _content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 800, 700)];
  contentVC.view = _content;

  _pageHost = [[NSView alloc] initWithFrame:NSZeroRect];
  _pageHost.translatesAutoresizingMaskIntoConstraints = NO;
  [_content addSubview:_pageHost];
  _bar = [self buildPlayerBar];
  [_content addSubview:_bar];
  [NSLayoutConstraint activateConstraints:@[
    [_pageHost.leadingAnchor constraintEqualToAnchor:_content.leadingAnchor],
    [_pageHost.trailingAnchor constraintEqualToAnchor:_content.trailingAnchor],
    [_pageHost.topAnchor constraintEqualToAnchor:_content.safeAreaLayoutGuide.topAnchor],
    [_pageHost.bottomAnchor constraintEqualToAnchor:_bar.topAnchor],
    [_bar.leadingAnchor constraintEqualToAnchor:_content.leadingAnchor],
    [_bar.trailingAnchor constraintEqualToAnchor:_content.trailingAnchor],
    [_bar.bottomAnchor constraintEqualToAnchor:_content.bottomAnchor],
  ]];

  _split = [NSSplitViewController new];
  NSSplitViewItem* sideItem;
  if (@available(macOS 11.0, *)) sideItem = [NSSplitViewItem sidebarWithViewController:sideVC];
  else sideItem = [NSSplitViewItem splitViewItemWithViewController:sideVC];
  sideItem.minimumThickness = 200;
  sideItem.maximumThickness = 280;
  sideItem.canCollapse = NO;
  NSSplitViewItem* mainItem = [NSSplitViewItem splitViewItemWithViewController:contentVC];
  [_split addSplitViewItem:sideItem];
  [_split addSplitViewItem:mainItem];
  _window.contentViewController = _split;
  NSRect r = saved.empty() ? NSZeroRect : NSRectFromString(NS(saved));
  if (r.size.width >= 860 && r.size.height >= 580) {
    [_window setFrame:r display:NO];
  } else {
    [_window setContentSize:NSMakeSize(1060, 720)];
    [_window center];
  }
}

- (WDPlayerBar*)buildPlayerBar {
  WDPlayerBar* bar = [[WDPlayerBar alloc] initWithFrame:NSZeroRect];
  bar.translatesAutoresizingMaskIntoConstraints = NO;
  bar.material = NSVisualEffectMaterialHeaderView;
  bar.blendingMode = NSVisualEffectBlendingModeWithinWindow;
  bar.accessibilityLabel = @"Player";
  bar.accessibilityRole = NSAccessibilityGroupRole;
  NSBox* line = [[NSBox alloc] initWithFrame:NSZeroRect];
  line.boxType = NSBoxSeparator;
  line.translatesAutoresizingMaskIntoConstraints = NO;
  [bar addSubview:line];

  bar.prevButton = WDButton(@"Previous", @"backward.fill", self, @selector(previousFavorite:));
  bar.playButton = WDButton(@"Play", @"play.fill", self, @selector(togglePlay:));
  bar.stopButton = WDButton(@"Stop", @"stop.fill", self, @selector(stopPlaying:));
  bar.nextButton = WDButton(@"Next", @"forward.fill", self, @selector(nextFavorite:));
  for (NSButton* b in @[ bar.prevButton, bar.playButton, bar.stopButton, bar.nextButton ]) b.controlSize = NSControlSizeRegular;
  bar.logo = [NSImageView imageViewWithImage:WDSymbol(@"radio", 22) ?: [NSImage new]];
  bar.logo.wantsLayer = YES;
  bar.logo.layer.cornerRadius = 6;
  bar.logo.layer.masksToBounds = YES;
  bar.logo.imageScaling = NSImageScaleProportionallyUpOrDown;
  [bar.logo.widthAnchor constraintEqualToConstant:40].active = YES;
  [bar.logo.heightAnchor constraintEqualToConstant:40].active = YES;
  bar.logo.accessibilityElement = NO;
  bar.stationLabel = WDLabel(@"Nothing playing", 13, NSFontWeightSemibold);
  bar.titleLabel = WDSecondaryLabel(@"");
  NSStackView* info = WDStack(@[ bar.stationLabel, bar.titleLabel ], 2);
  [info setContentHuggingPriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  bar.favButton = WDButton(@"Add to Favorites", @"heart", self, @selector(toggleFavorite:));
  bar.favButton.controlSize = NSControlSizeRegular;
  bar.volume = WDSlider(@"Volume", 0, 100, self, @selector(volumeChanged:));
  [bar.volume.widthAnchor constraintEqualToConstant:140].active = YES;
  bar.volume.step = 5;
  bar.volume.describe = ^NSString*(double v) {
    return [NSString stringWithFormat:@"%d percent", (int)lround(v)];
  };
  bar.volume.doubleValue = gCore->library().settings.volume * 100;
  NSImageView* speaker = [NSImageView imageViewWithImage:WDSymbol(@"speaker.wave.2", 13) ?: [NSImage new]];
  speaker.accessibilityElement = NO;
  NSStackView* row = WDRow(@[ bar.prevButton, bar.playButton, bar.stopButton, bar.nextButton, bar.logo, info, bar.favButton, speaker,
                              bar.volume ],
                           10);
  [row setCustomSpacing:18 afterView:bar.nextButton];
  [row setCustomSpacing:18 afterView:info];
  row.translatesAutoresizingMaskIntoConstraints = NO;
  [bar addSubview:row];
  [NSLayoutConstraint activateConstraints:@[
    [line.topAnchor constraintEqualToAnchor:bar.topAnchor],
    [line.leadingAnchor constraintEqualToAnchor:bar.leadingAnchor],
    [line.trailingAnchor constraintEqualToAnchor:bar.trailingAnchor],
    [row.leadingAnchor constraintEqualToAnchor:bar.leadingAnchor constant:20],
    [row.trailingAnchor constraintEqualToAnchor:bar.trailingAnchor constant:-20],
    [row.topAnchor constraintEqualToAnchor:bar.topAnchor constant:12],
    [row.bottomAnchor constraintEqualToAnchor:bar.bottomAnchor constant:-12],
  ]];
  return bar;
}

// ------------------------------------------------------------------------------------------------
#pragma mark Sidebar

- (NSInteger)outlineView:(NSOutlineView*)ov numberOfChildrenOfItem:(id)item {
  return item ? (NSInteger)((WDSidebarItem*)item).children.count : (NSInteger)_groups.count;
}
- (id)outlineView:(NSOutlineView*)ov child:(NSInteger)index ofItem:(id)item {
  return item ? ((WDSidebarItem*)item).children[(NSUInteger)index] : _groups[(NSUInteger)index];
}
- (BOOL)outlineView:(NSOutlineView*)ov isItemExpandable:(id)item {
  return ((WDSidebarItem*)item).children != nil;
}
- (BOOL)outlineView:(NSOutlineView*)ov isGroupItem:(id)item {
  return ((WDSidebarItem*)item).pageId == nil;
}
- (BOOL)outlineView:(NSOutlineView*)ov shouldSelectItem:(id)item {
  return ((WDSidebarItem*)item).pageId != nil;
}
- (BOOL)outlineView:(NSOutlineView*)ov shouldShowOutlineCellForItem:(id)item {
  return NO;
}
- (BOOL)outlineView:(NSOutlineView*)ov shouldCollapseItem:(id)item {
  return NO;
}
- (NSView*)outlineView:(NSOutlineView*)ov viewForTableColumn:(NSTableColumn*)col item:(id)item {
  WDSidebarItem* it = item;
  if (!it.pageId) {
    NSTableCellView* v = [ov makeViewWithIdentifier:@"header" owner:self];
    if (!v) {
      v = [[NSTableCellView alloc] initWithFrame:NSZeroRect];
      v.identifier = @"header";
      NSTextField* t = WDLabel(@"", 11, NSFontWeightSemibold);
      t.textColor = NSColor.secondaryLabelColor;
      t.translatesAutoresizingMaskIntoConstraints = NO;
      [v addSubview:t];
      v.textField = t;
      [NSLayoutConstraint activateConstraints:@[
        [t.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:4],
        [t.centerYAnchor constraintEqualToAnchor:v.centerYAnchor],
      ]];
    }
    v.textField.stringValue = it.title;
    return v;
  }
  NSTableCellView* v = [ov makeViewWithIdentifier:@"page" owner:self];
  if (!v) {
    v = [[NSTableCellView alloc] initWithFrame:NSZeroRect];
    v.identifier = @"page";
    NSImageView* img = [NSImageView new];
    img.translatesAutoresizingMaskIntoConstraints = NO;
    NSTextField* t = WDLabel(@"", 13, NSFontWeightRegular);
    t.translatesAutoresizingMaskIntoConstraints = NO;
    [v addSubview:img];
    [v addSubview:t];
    v.imageView = img;
    v.textField = t;
    [NSLayoutConstraint activateConstraints:@[
      [img.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:2],
      [img.centerYAnchor constraintEqualToAnchor:v.centerYAnchor],
      [img.widthAnchor constraintEqualToConstant:20],
      [t.leadingAnchor constraintEqualToAnchor:img.trailingAnchor constant:8],
      [t.trailingAnchor constraintEqualToAnchor:v.trailingAnchor constant:-4],
      [t.centerYAnchor constraintEqualToAnchor:v.centerYAnchor],
    ]];
  }
  v.imageView.image = WDSymbol(it.symbol, 14);
  v.imageView.accessibilityElement = NO;
  v.textField.stringValue = it.title;
  return v;
}
- (void)outlineViewSelectionDidChange:(NSNotification*)n {
  if (_suppressSidebarAction) return;
  WDSidebarItem* it = [_sidebar itemAtRow:_sidebar.selectedRow];
  if (it.pageId) [self showPageId:it.pageId focus:NO];
}

// ------------------------------------------------------------------------------------------------
#pragma mark Pages

- (NSViewController<WDPage>*)pageFor:(NSString*)pageId {
  NSViewController<WDPage>* p = _pages[pageId];
  if (p) return p;
  NSString* title = @"";
  for (auto& pi : wd::pages())
    if ([NS(pi.id) isEqualToString:pageId]) title = NS(pi.title);
  if ([pageId isEqualToString:@"now"]) p = [WDNowPlayingPage new];
  else if ([pageId isEqualToString:@"sound"]) p = [WDSoundPage new];
  else if ([pageId isEqualToString:@"settings"]) p = [WDSettingsPage new];
  else {
    NSDictionary* modes = @{
      @"favorites" : @(WDListFavorites),
      @"recent" : @(WDListRecent),
      @"search" : @(WDListSearch),
      @"popular" : @(WDListPopular),
      @"trending" : @(WDListTrending),
      @"near" : @(WDListNear),
      @"hd" : @(WDListHD),
      @"internet" : @(WDListInternet),
      @"countries" : @(WDListCountries),
      @"genres" : @(WDListGenres),
      @"languages" : @(WDListLanguages),
    };
    p = [[WDStationListPage alloc] initWithMode:(WDListMode)[modes[pageId] integerValue] title:title];
  }
  _pages[pageId] = p;
  return p;
}

- (void)showPageId:(NSString*)pageId {
  [self showPageId:pageId focus:YES];
}

- (void)showPageId:(NSString*)pageId focus:(BOOL)focus {
  NSViewController<WDPage>* p = [self pageFor:pageId];
  if (![_currentPageId isEqualToString:pageId]) {
    for (NSView* v in [_pageHost.subviews copy]) [v removeFromSuperview];
    NSView* v = p.view;
    v.translatesAutoresizingMaskIntoConstraints = NO;
    [_pageHost addSubview:v];
    [NSLayoutConstraint activateConstraints:@[
      [v.leadingAnchor constraintEqualToAnchor:_pageHost.leadingAnchor],
      [v.trailingAnchor constraintEqualToAnchor:_pageHost.trailingAnchor],
      [v.topAnchor constraintEqualToAnchor:_pageHost.topAnchor],
      [v.bottomAnchor constraintEqualToAnchor:_pageHost.bottomAnchor],
    ]];
    _currentPageId = pageId;
    _bar.hidden = [pageId isEqualToString:@"now"];
    // keep the sidebar selection in step
    for (NSInteger r = 0; r < _sidebar.numberOfRows; ++r) {
      WDSidebarItem* it = [_sidebar itemAtRow:r];
      if ([it.pageId isEqualToString:pageId] && _sidebar.selectedRow != r) {
        _suppressSidebarAction = YES;
        [_sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)r] byExtendingSelection:NO];
        _suppressSidebarAction = NO;
      }
    }
  }
  [p pageDidAppear];
  // Chosen with a key or button: focus goes to the page. Chosen in the sidebar: focus stays there,
  // so arrowing through the sidebar never pulls the screen reader away.
  if (focus) [p focusFirstControl];
}

- (NSViewController<WDPage>*)currentPage {
  return _currentPageId ? _pages[_currentPageId] : nil;
}

// ------------------------------------------------------------------------------------------------
#pragma mark Timer

- (void)tick:(NSTimer*)t {
  if (!gCore) return;
  for (auto& line : gCore->tick()) WDAnnounce(NS(line));
  uint64_t v = gCore->library().version();
  if (v != _libVersion) {
    _libVersion = v;
    for (NSViewController<WDPage>* p in _pages.allValues) [p libraryChanged];
  }
  [[self currentPage] tick];
  [self updatePlayerBar];
}

- (void)updatePlayerBar {
  wd::PlayerStatus st = gCore->player().status();
  bool active = st.state == wd::PlayState::Playing || st.state == wd::PlayState::Buffering ||
                st.state == wd::PlayState::Connecting || st.state == wd::PlayState::Reconnecting;
  NSString* playTitle = active ? @"Pause" : @"Play";
  if (![_bar.playButton.title isEqualToString:playTitle]) {
    _bar.playButton.title = playTitle;
    _bar.playButton.accessibilityLabel = playTitle;
    _bar.playButton.image = WDSymbol(active ? @"pause.fill" : @"play.fill", 14);
  }
  wd::Station s = gCore->currentStation();
  NSString* name = s.empty() ? @"Nothing playing" : NS(gCore->library().displayName(s));
  NSString* sub = st.state == wd::PlayState::Playing ? NS(st.title.empty() ? s.location() : st.title) : NS(st.message);
  if (st.state == wd::PlayState::Stopped) sub = s.empty() ? @"Choose a station to start" : @"Stopped";
  if (![_bar.stationLabel.stringValue isEqualToString:name]) _bar.stationLabel.stringValue = name;
  if (![_bar.titleLabel.stringValue isEqualToString:sub]) _bar.titleLabel.stringValue = sub;
  BOOL fav = gCore->currentIsFavorite();
  NSString* favTitle = fav ? @"Remove from Favorites" : @"Add to Favorites";
  if (![_bar.favButton.title isEqualToString:favTitle]) {
    _bar.favButton.title = favTitle;
    _bar.favButton.accessibilityLabel = favTitle;
    _bar.favButton.image = WDSymbol(fav ? @"heart.fill" : @"heart", 14);
  }
  _bar.favButton.enabled = !s.empty();
  double vol = gCore->library().settings.volume * 100;
  if (fabs(_bar.volume.doubleValue - vol) > 0.5 && !_bar.volume.isHighlighted) _bar.volume.doubleValue = vol;
  std::string key = s.key() + "|" + s.favicon;
  if (key != _lastStationKeyForBar) {
    _lastStationKeyForBar = key;
    WDLoadFavicon(s.favicon, _bar.logo, WDSymbol(@"radio", 22));
  }
  [self updateNowPlayingInfo:st station:s];
}

// ------------------------------------------------------------------------------------------------
#pragma mark Commands

- (void)playStation:(const wd::Station&)s {
  gCore->play(s);
}
- (IBAction)togglePlay:(id)sender {
  gCore->togglePlay();
}
- (IBAction)stopPlaying:(id)sender {
  gCore->stop();
  WDAnnounce(@"Stopped.");
}
- (IBAction)previousFavorite:(id)sender {
  gCore->nextFavorite(-1);
}
- (IBAction)nextFavorite:(id)sender {
  gCore->nextFavorite(+1);
}
- (IBAction)volumeUp:(id)sender {
  gCore->nudgeVolume(0.05f);
}
- (IBAction)volumeDown:(id)sender {
  gCore->nudgeVolume(-0.05f);
}
- (IBAction)toggleMute:(id)sender {
  gCore->toggleMute();
}
- (IBAction)volumeChanged:(NSSlider*)sender {
  gCore->setVolume((float)(sender.doubleValue / 100.0));
}
- (IBAction)toggleRecording:(id)sender {
  gCore->toggleRecording();
}
- (IBAction)openRecordingsFolder:(id)sender {
  gCore->openRecordingsFolder();
}
- (IBAction)addStationByAddress:(id)sender {
  WDAddStationDialog* d = [WDAddStationDialog new];
  [d run];
}
- (IBAction)whatsPlaying:(id)sender {
  WDAnnounce(NS(gCore->describeNowPlaying()));
}
- (IBAction)toggleOriginalSound:(id)sender {
  gCore->toggleOriginalSound();
}

// The station a Station-menu command applies to: the selected one in the visible list, else the playing one.
- (wd::Station)targetStation {
  wd::Station s;
  NSViewController<WDPage>* p = [self currentPage];
  if ([p respondsToSelector:@selector(selectedStation:)] && [p selectedStation:&s]) return s;
  return gCore->currentStation();
}

- (IBAction)toggleFavorite:(id)sender {
  if (sender == _bar.favButton) {
    gCore->toggleFavoriteCurrent();
    return;
  }
  wd::Station s = [self targetStation];
  if (s.empty()) {
    WDAnnounce(@"No station is selected or playing.");
    return;
  }
  if (gCore->library().isFavorite(s)) gCore->removeFavorite(s);
  else gCore->addFavorite(s);
}

- (IBAction)stationDetails:(id)sender {
  wd::Station s = [self targetStation];
  if (s.empty()) {
    WDAnnounce(@"No station is selected or playing.");
    return;
  }
  [self showDetailsFor:s];
}

- (IBAction)copyStreamAddress:(id)sender {
  wd::Station s = [self targetStation];
  if (s.empty()) return;
  [NSPasteboard.generalPasteboard clearContents];
  [NSPasteboard.generalPasteboard setString:NS(s.playUrl()) forType:NSPasteboardTypeString];
  WDAnnounce(@"Stream address copied.");
}

- (IBAction)openWebsite:(id)sender {
  wd::Station s = [self targetStation];
  if (s.homepage.empty()) {
    WDAnnounce(@"This station has no website listed.");
    return;
  }
  NSURL* u = [NSURL URLWithString:NS(s.homepage)];
  if (u && ([u.scheme isEqualToString:@"http"] || [u.scheme isEqualToString:@"https"])) [[NSWorkspace sharedWorkspace] openURL:u];
}

- (void)showDetailsFor:(const wd::Station&)s {
  std::string t;
  t += "Name: " + s.name + "\n";
  if (!s.location().empty()) t += "Location: " + s.location() + "\n";
  if (!s.language.empty()) t += "Language: " + wd::titleCase(s.language) + "\n";
  if (!s.genre(8).empty()) t += "Genre: " + s.genre(8) + "\n";
  if (!s.quality().empty()) t += "Quality: " + s.quality() + "\n";
  if (s.isHdRadio()) t += "HD Radio channel: " + s.hdChannel() + "\n";
  if (!s.homepage.empty()) t += "Website: " + s.homepage + "\n";
  t += "Stream address: " + s.playUrl() + "\n";
  if (s.url != s.playUrl() && !s.url.empty()) t += "Listed address: " + s.url + "\n";
  if (s.votes) t += wd::format("Votes: %d\n", s.votes);
  if (!s.uuid.empty()) t += "Directory id: " + s.uuid + "\n";
  int fi = gCore->library().findFavorite(s);
  if (fi >= 0 && !gCore->library().favorites[(size_t)fi].note.empty()) t += "Note: " + gCore->library().favorites[(size_t)fi].note + "\n";

  NSAlert* a = [NSAlert new];
  a.messageText = NS(s.name);
  a.informativeText = @"Station details";
  NSScrollView* sv = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 460, 200)];
  NSTextView* tv = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 460, 200)];
  tv.editable = NO;
  tv.selectable = YES;
  tv.string = NS(t);
  tv.font = [NSFont systemFontOfSize:13];
  tv.accessibilityLabel = @"Station details";
  sv.documentView = tv;
  sv.hasVerticalScroller = YES;
  a.accessoryView = sv;
  [a addButtonWithTitle:@"Play"];
  BOOL fav = gCore->library().isFavorite(s);
  [a addButtonWithTitle:fav ? @"Remove from Favorites" : @"Add to Favorites"];
  [a addButtonWithTitle:@"Copy Stream Address"];
  [a addButtonWithTitle:@"Close"];
  a.window.initialFirstResponder = tv;
  NSModalResponse r = [a runModal];
  if (r == NSAlertFirstButtonReturn) gCore->play(s);
  else if (r == NSAlertSecondButtonReturn) {
    if (fav) gCore->removeFavorite(s);
    else gCore->addFavorite(s);
  } else if (r == NSAlertThirdButtonReturn) {
    [NSPasteboard.generalPasteboard clearContents];
    [NSPasteboard.generalPasteboard setString:NS(s.playUrl()) forType:NSPasteboardTypeString];
    WDAnnounce(@"Stream address copied.");
  }
}

- (void)renameFavoriteAtIndex:(NSInteger)index {
  auto& favs = gCore->library().favorites;
  if (index < 0 || index >= (NSInteger)favs.size()) return;
  NSAlert* a = [NSAlert new];
  a.messageText = @"Rename Favorite";
  a.informativeText = [NSString stringWithFormat:@"A name of your own for %@. Leave it empty to use the station's name.",
                                                 NS(favs[(size_t)index].station.name)];
  NSTextField* f = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 320, 24)];
  f.stringValue = NS(favs[(size_t)index].displayName());
  f.accessibilityLabel = @"Name";
  a.accessoryView = f;
  [a addButtonWithTitle:@"Rename"];
  [a addButtonWithTitle:@"Cancel"];
  a.window.initialFirstResponder = f;
  if ([a runModal] == NSAlertFirstButtonReturn) {
    gCore->library().renameFavorite((int)index, STD(f.stringValue));
    gCore->library().save();
    WDAnnounce(@"Renamed.");
  }
}

- (IBAction)showHelp:(id)sender {
  if (!_helpWindow) {
    _helpWindow = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 640, 640)
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    _helpWindow.title = @"Berry Burst Radio Help";
    _helpWindow.releasedWhenClosed = NO;
    NSScrollView* sv = [[NSScrollView alloc] initWithFrame:_helpWindow.contentView.bounds];
    sv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    sv.hasVerticalScroller = YES;
    NSTextView* tv = [[NSTextView alloc] initWithFrame:sv.bounds];
    tv.autoresizingMask = NSViewWidthSizable;
    tv.editable = NO;
    tv.selectable = YES;
    tv.textContainerInset = NSMakeSize(20, 20);
    tv.accessibilityLabel = @"Help";
    // headings in bold
    NSMutableAttributedString* text = [NSMutableAttributedString new];
    NSArray* lines = [NS(wd::helpText(true)) componentsSeparatedByString:@"\n"];
    for (NSUInteger i = 0; i < lines.count; ++i) {
      NSString* l = lines[i];
      BOOL heading = l.length > 0 && l.length < 40 && ![l hasPrefix:@" "] && (i + 1 < lines.count) && [lines[i + 1] length] > 0 &&
                     ![l hasSuffix:@"."];
      NSDictionary* attrs = @{
        NSFontAttributeName : heading ? [NSFont systemFontOfSize:(i == 0 ? 20 : 15) weight:NSFontWeightSemibold]
                                      : [NSFont systemFontOfSize:13],
        NSForegroundColorAttributeName : NSColor.labelColor
      };
      [text appendAttributedString:[[NSAttributedString alloc] initWithString:[l stringByAppendingString:@"\n"] attributes:attrs]];
    }
    [tv.textStorage setAttributedString:text];
    sv.documentView = tv;
    _helpWindow.contentView = sv;
    [_helpWindow center];
    _helpWindow.initialFirstResponder = tv;
  }
  [_helpWindow makeKeyAndOrderFront:nil];
}

- (IBAction)goPage:(NSMenuItem*)sender {
  [self showPageId:sender.representedObject];
}

- (IBAction)goSearch:(id)sender {
  [self showPageId:@"search"];
  [(WDStationListPage*)[self pageFor:@"search"] focusSearchField];
}

- (IBAction)openSettings:(id)sender {
  [self showPageId:@"settings"];
}

- (IBAction)chooseProfile:(NSMenuItem*)sender {
  gCore->selectProfile(STD(sender.representedObject));
  const wd::RadioProfileInfo* p = wd::findProfile(STD(sender.representedObject));
  if (p) WDAnnounce([NSString stringWithFormat:@"Radio: %@.", WDRadioTitle(*p)]);
  [self.currentPage tick];
}

// ------------------------------------------------------------------------------------------------
#pragma mark Menus

static NSMenuItem* item(NSString* title, SEL action, NSString* key, NSEventModifierFlags mods) {
  NSMenuItem* i = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key ?: @""];
  i.keyEquivalentModifierMask = mods;
  return i;
}

- (void)buildMenus {
  NSMenu* main = [NSMenu new];
  const NSEventModifierFlags cmd = NSEventModifierFlagCommand;

  // App
  NSMenuItem* appItem = [NSMenuItem new];
  NSMenu* app = [[NSMenu alloc] initWithTitle:@"Berry Burst Radio"];
  [app addItem:item(@"About Berry Burst Radio", @selector(orderFrontStandardAboutPanel:), nil, 0)];
  [app addItem:NSMenuItem.separatorItem];
  [app addItem:item(@"Settings…", @selector(openSettings:), @",", cmd)];
  [app addItem:NSMenuItem.separatorItem];
  [app addItem:item(@"Hide Berry Burst Radio", @selector(hide:), @"h", cmd)];
  [app addItem:item(@"Hide Others", @selector(hideOtherApplications:), @"h", cmd | NSEventModifierFlagOption)];
  [app addItem:item(@"Show All", @selector(unhideAllApplications:), nil, 0)];
  [app addItem:NSMenuItem.separatorItem];
  [app addItem:item(@"Quit Berry Burst Radio", @selector(terminate:), @"q", cmd)];
  appItem.submenu = app;
  [main addItem:appItem];

  // Edit (so text fields get Cut/Copy/Paste)
  NSMenuItem* editItem = [NSMenuItem new];
  NSMenu* edit = [[NSMenu alloc] initWithTitle:@"Edit"];
  [edit addItem:item(@"Undo", NSSelectorFromString(@"undo:"), @"z", cmd)];
  [edit addItem:item(@"Redo", NSSelectorFromString(@"redo:"), @"z", cmd | NSEventModifierFlagShift)];
  [edit addItem:NSMenuItem.separatorItem];
  [edit addItem:item(@"Cut", @selector(cut:), @"x", cmd)];
  [edit addItem:item(@"Copy", @selector(copy:), @"c", cmd)];
  [edit addItem:item(@"Paste", @selector(paste:), @"v", cmd)];
  [edit addItem:item(@"Select All", @selector(selectAll:), @"a", cmd)];
  editItem.submenu = edit;
  [main addItem:editItem];

  // Playback
  NSMenuItem* playItem = [NSMenuItem new];
  NSMenu* play = [[NSMenu alloc] initWithTitle:@"Playback"];
  [play addItem:item(@"Play", @selector(togglePlay:), @"p", cmd)];
  [play addItem:item(@"Stop", @selector(stopPlaying:), @".", cmd)];
  [play addItem:NSMenuItem.separatorItem];
  [play addItem:item(@"Previous Favorite", @selector(previousFavorite:), @"[", cmd)];
  [play addItem:item(@"Next Favorite", @selector(nextFavorite:), @"]", cmd)];
  [play addItem:NSMenuItem.separatorItem];
  unichar up = NSUpArrowFunctionKey, down = NSDownArrowFunctionKey;
  [play addItem:item(@"Volume Up", @selector(volumeUp:), [NSString stringWithCharacters:&up length:1], cmd)];
  [play addItem:item(@"Volume Down", @selector(volumeDown:), [NSString stringWithCharacters:&down length:1], cmd)];
  [play addItem:item(@"Mute", @selector(toggleMute:), @"0", cmd)];
  [play addItem:NSMenuItem.separatorItem];
  [play addItem:item(@"Record", @selector(toggleRecording:), @"r", cmd)];
  [play addItem:item(@"Open Recordings Folder", @selector(openRecordingsFolder:), nil, 0)];
  [play addItem:NSMenuItem.separatorItem];
  [play addItem:item(@"What's Playing", @selector(whatsPlaying:), @"i", cmd)];
  playItem.submenu = play;
  [main addItem:playItem];

  // Station
  NSMenuItem* stItem = [NSMenuItem new];
  NSMenu* st = [[NSMenu alloc] initWithTitle:@"Station"];
  [st addItem:item(@"Add Station by Address\u2026", @selector(addStationByAddress:), @"n", cmd)];
  [st addItem:NSMenuItem.separatorItem];
  [st addItem:item(@"Add to Favorites", @selector(toggleFavorite:), @"d", cmd)];
  [st addItem:item(@"Station Details…", @selector(stationDetails:), nil, 0)];
  [st addItem:item(@"Copy Stream Address", @selector(copyStreamAddress:), nil, 0)];
  [st addItem:item(@"Open Station Website", @selector(openWebsite:), nil, 0)];
  stItem.submenu = st;
  [main addItem:stItem];

  // Sound
  NSMenuItem* soundItem = [NSMenuItem new];
  _soundMenu = [[NSMenu alloc] initWithTitle:@"Sound"];
  soundItem.submenu = _soundMenu;
  [self refreshSoundMenus];
  [main addItem:soundItem];

  // Go
  NSMenuItem* goItem = [NSMenuItem new];
  NSMenu* go = [[NSMenu alloc] initWithTitle:@"Go"];
  NSString* lastGroup = nil;
  for (auto& p : wd::pages()) {
    NSString* pid = NS(p.id);
    if ([pid isEqualToString:@"settings"]) continue;  // in the app menu (Command-comma)
    if (lastGroup && ![lastGroup isEqualToString:NS(p.group)]) [go addItem:NSMenuItem.separatorItem];
    lastGroup = NS(p.group);
    NSMenuItem* i;
    if ([pid isEqualToString:@"search"]) {
      i = item(@"Search for Stations", @selector(goSearch:), @"f", cmd);
    } else {
      NSString* key = *p.key ? NS(p.key) : @"";
      i = item(NS(p.title), @selector(goPage:), key, key.length ? cmd : 0);
    }
    i.representedObject = pid;
    [go addItem:i];
  }
  goItem.submenu = go;
  [main addItem:goItem];

  // Window
  NSMenuItem* winItem = [NSMenuItem new];
  NSMenu* win = [[NSMenu alloc] initWithTitle:@"Window"];
  [win addItem:item(@"Minimize", @selector(performMiniaturize:), @"m", cmd)];
  [win addItem:item(@"Zoom", @selector(performZoom:), nil, 0)];
  [win addItem:NSMenuItem.separatorItem];
  [win addItem:item(@"Bring All to Front", @selector(arrangeInFront:), nil, 0)];
  winItem.submenu = win;
  [main addItem:winItem];
  NSApp.windowsMenu = win;

  // Help
  NSMenuItem* helpItem = [NSMenuItem new];
  NSMenu* help = [[NSMenu alloc] initWithTitle:@"Help"];
  [help addItem:item(@"Berry Burst Radio Help", @selector(showHelp:), @"?", cmd)];
  helpItem.submenu = help;
  [main addItem:helpItem];
  NSApp.helpMenu = help;

  NSApp.mainMenu = main;
}

- (void)refreshSoundMenus {
  [_soundMenu removeAllItems];
  [_soundMenu addItem:item(@"Original Sound", @selector(toggleOriginalSound:), @"b", NSEventModifierFlagCommand)];
  [_soundMenu addItem:NSMenuItem.separatorItem];
  // Type of radio -> Brand -> Model, as on Now Playing
  for (auto& type : wd::radioTypes()) {
    if (type == wd::kOriginalProfileId) continue;
    std::string typeName = type;
    for (auto& c : wd::profileCategories())
      if (c.id == type) typeName = c.name;
    NSMenuItem* ti = [[NSMenuItem alloc] initWithTitle:NS(typeName) action:nil keyEquivalent:@""];
    NSMenu* brands = [[NSMenu alloc] initWithTitle:NS(typeName)];
    for (auto& brand : wd::brandsOfType(type)) {
      NSMenuItem* bi = [[NSMenuItem alloc] initWithTitle:NS(brand) action:nil keyEquivalent:@""];
      NSMenu* models = [[NSMenu alloc] initWithTitle:NS(brand)];
      for (size_t i : wd::modelsOf(type, brand)) {
        const wd::RadioProfileInfo& p = wd::radioProfiles()[i];
        NSMenuItem* mi = item(NS(wd::modelLabel(p)), @selector(chooseProfile:), nil, 0);
        mi.representedObject = NS(p.id);
        [models addItem:mi];
      }
      bi.submenu = models;
      [brands addItem:bi];
    }
    ti.submenu = brands;
    [_soundMenu addItem:ti];
  }
  [_soundMenu addItem:NSMenuItem.separatorItem];
  NSMenuItem* knobs = item(@"Radio Sound Settings", @selector(goPage:), nil, 0);
  knobs.representedObject = @"sound";
  [_soundMenu addItem:knobs];
}

- (BOOL)validateMenuItem:(NSMenuItem*)mi {
  SEL a = mi.action;
  if (!gCore) return NO;
  if (a == @selector(togglePlay:)) {
    mi.title = gCore->player().active() ? @"Pause" : @"Play";
    return YES;
  }
  if (a == @selector(toggleRecording:)) {
    mi.title = gCore->isRecording() ? @"Stop Recording" : @"Record";
    return YES;
  }
  if (a == @selector(toggleMute:)) {
    mi.state = gCore->library().settings.muted ? NSControlStateValueOn : NSControlStateValueOff;
    return YES;
  }
  if (a == @selector(toggleOriginalSound:)) {
    mi.state = gCore->library().settings.bypass || gCore->library().settings.profileId == wd::kOriginalProfileId
                   ? NSControlStateValueOn
                   : NSControlStateValueOff;
    return YES;
  }
  if (a == @selector(chooseProfile:)) {
    const auto& s = gCore->library().settings;
    mi.state = !s.bypass && STD(mi.representedObject) == s.profileId ? NSControlStateValueOn : NSControlStateValueOff;
    return YES;
  }
  if (a == @selector(toggleFavorite:)) {
    wd::Station s = [self targetStation];
    mi.title = !s.empty() && gCore->library().isFavorite(s) ? @"Remove from Favorites" : @"Add to Favorites";
    return !s.empty();
  }
  if (a == @selector(stationDetails:) || a == @selector(copyStreamAddress:)) return ![self targetStation].empty();
  if (a == @selector(openWebsite:)) return ![self targetStation].homepage.empty();
  if (a == @selector(goPage:)) {
    mi.state = [_currentPageId isEqualToString:mi.representedObject] ? NSControlStateValueOn : NSControlStateValueOff;
    return YES;
  }
  return YES;
}

// ------------------------------------------------------------------------------------------------
#pragma mark Media keys and Now Playing (Control Center)

- (void)setupMediaKeys {
  if (@available(macOS 10.12.2, *)) {
    MPRemoteCommandCenter* c = [MPRemoteCommandCenter sharedCommandCenter];
    [c.togglePlayPauseCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent* e) {
      gCore->togglePlay();
      return MPRemoteCommandHandlerStatusSuccess;
    }];
    [c.playCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent* e) {
      if (!gCore->player().active()) gCore->togglePlay();
      return MPRemoteCommandHandlerStatusSuccess;
    }];
    [c.pauseCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent* e) {
      if (gCore->player().active()) gCore->togglePlay();
      return MPRemoteCommandHandlerStatusSuccess;
    }];
    [c.stopCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent* e) {
      gCore->stop();
      return MPRemoteCommandHandlerStatusSuccess;
    }];
    [c.nextTrackCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent* e) {
      gCore->nextFavorite(+1);
      return MPRemoteCommandHandlerStatusSuccess;
    }];
    [c.previousTrackCommand addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent* e) {
      gCore->nextFavorite(-1);
      return MPRemoteCommandHandlerStatusSuccess;
    }];
  }
}

- (void)updateNowPlayingInfo:(const wd::PlayerStatus&)st station:(const wd::Station&)s {
  if (@available(macOS 10.12.2, *)) {
    std::string info = std::to_string((int)st.state) + "|" + s.name + "|" + st.title;
    if (info == _lastNowInfo) return;
    _lastNowInfo = info;
    MPNowPlayingInfoCenter* c = [MPNowPlayingInfoCenter defaultCenter];
    if (s.empty()) {
      c.nowPlayingInfo = nil;
      c.playbackState = MPNowPlayingPlaybackStateStopped;
      return;
    }
    NSString* name = NS(gCore->library().displayName(s));
    c.nowPlayingInfo = @{
      MPMediaItemPropertyTitle : st.title.empty() ? name : NS(st.title),
      MPMediaItemPropertyArtist : name,
      MPNowPlayingInfoPropertyIsLiveStream : @YES,
      MPNowPlayingInfoPropertyMediaType : @(MPNowPlayingInfoMediaTypeAudio),
    };
    bool active = gCore->player().active();
    c.playbackState = active ? MPNowPlayingPlaybackStatePlaying : MPNowPlayingPlaybackStatePaused;
  }
}

@end

int main(int argc, const char* argv[]) {
  for (int i = 1; i < argc; ++i) {
    // "Berry Burst Radio" --selftest: the same checks as the Windows version's Self-test (no window).
    bool audio = strcmp(argv[i], "--selftest-audio") == 0;
    if (audio || strcmp(argv[i], "--selftest") == 0) {
      bool ok = false;
      wd::runSelfTest(
          [](const std::string& l) {
            printf("%s\n", l.c_str());
            fflush(stdout);
          },
          ok, audio);
      return ok ? 0 : 1;
    }
  }
  @autoreleasepool {
    NSApplication* app = [NSApplication sharedApplication];
    app.activationPolicy = NSApplicationActivationPolicyRegular;
    WDAppDelegate* d = [WDAppDelegate new];
    app.delegate = d;
    [app run];
  }
  return 0;
}
