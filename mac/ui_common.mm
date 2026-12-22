// Berry Burst Radio for Mac — UI helpers.
#import "ui_common.h"

#import <objc/runtime.h>

#include <algorithm>
#include <cmath>

#include "http.h"

bool gQuietAnnouncements = false;

// Tab stops on every enabled, visible control, whatever the Keyboard navigation setting (see ui_common.h).
static BOOL WDCanTakeFocus(NSView* v) {
  if (!v.window || v.isHiddenOrHasHiddenAncestor) return NO;
  return ![v isKindOfClass:[NSControl class]] || ((NSControl*)v).isEnabled;
}

@implementation WDFocusButton
- (BOOL)acceptsFirstResponder {
  return self.isEnabled;
}
- (BOOL)canBecomeKeyView {
  return WDCanTakeFocus(self);
}
- (void)keyDown:(NSEvent*)e {
  NSEventModifierFlags m = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption);
  if (m == 0 && [e.charactersIgnoringModifiers isEqualToString:@" "]) {
    [self performClick:nil];
    return;
  }
  [super keyDown:e];
}
@end

@implementation WDFocusPopUpButton {
  NSMutableString* _typed;  // letters typed in the last second, to jump to an item
  NSTimeInterval _typedAt;
}
- (BOOL)acceptsFirstResponder {
  return self.isEnabled;
}
- (BOOL)canBecomeKeyView {
  return WDCanTakeFocus(self);
}

// The nearest item from i, going by step, that can be chosen; -1 if none.
- (NSInteger)choosableFrom:(NSInteger)i step:(NSInteger)step {
  for (NSInteger n = self.numberOfItems; i >= 0 && i < n; i += step) {
    NSMenuItem* it = [self itemAtIndex:i];
    if (it.isEnabled && !it.isSeparatorItem && !it.isHidden) return i;
  }
  return -1;
}

// Chooses item i as if picked from the menu: the action runs, and screen readers hear the new value.
- (void)chooseIndex:(NSInteger)i {
  if (i < 0 || i >= self.numberOfItems || i == self.indexOfSelectedItem) return;  // at an end: stays put, quietly
  [self selectItemAtIndex:i];
  [self sendAction:self.action to:self.target];
  NSAccessibilityPostNotification(self, NSAccessibilityValueChangedNotification);
}

- (void)typeToFind:(NSString*)s {
  NSTimeInterval now = NSDate.timeIntervalSinceReferenceDate;
  if (!_typed || now - _typedAt > 1.0) _typed = [NSMutableString string];
  _typedAt = now;
  [_typed appendString:s];
  NSString* first = [_typed substringToIndex:1];
  // the same letter again steps through the items starting with it, as on Windows
  BOOL repeat = [[_typed stringByReplacingOccurrencesOfString:first withString:@""] length] == 0;
  NSString* want = repeat ? first : _typed;
  NSInteger n = self.numberOfItems, cur = self.indexOfSelectedItem;
  NSInteger start = (repeat || cur < 0) ? cur + 1 : cur;
  for (NSInteger j = 0; j < n; ++j) {
    NSInteger i = ((start + j) % n + n) % n;
    NSMenuItem* it = [self itemAtIndex:i];
    if (!it.isEnabled || it.isSeparatorItem || it.isHidden) continue;
    NSStringCompareOptions o = NSCaseInsensitiveSearch | NSDiacriticInsensitiveSearch | NSAnchoredSearch;
    if ([it.title rangeOfString:want options:o].location != NSNotFound) {
      [self chooseIndex:i];
      return;
    }
  }
}

- (void)keyDown:(NSEvent*)e {
  NSEventModifierFlags m = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption);
  NSString* c = e.charactersIgnoringModifiers;
  unichar k = c.length == 1 ? [c characterAtIndex:0] : 0;
  if (m == NSEventModifierFlagOption && (k == NSDownArrowFunctionKey || k == NSUpArrowFunctionKey)) {
    [self performClick:nil];  // Option-Down opens the menu, like Alt-Down on Windows
    return;
  }
  if (m == 0 && k) {
    NSInteger cur = self.indexOfSelectedItem, last = self.numberOfItems - 1, to = -2, step = 1;
    switch (k) {
      case NSUpArrowFunctionKey:
      case NSLeftArrowFunctionKey: to = cur - 1, step = -1; break;
      case NSDownArrowFunctionKey:
      case NSRightArrowFunctionKey: to = cur + 1; break;
      case NSHomeFunctionKey: to = 0; break;
      case NSEndFunctionKey: to = last, step = -1; break;
      case NSPageUpFunctionKey: to = std::max<NSInteger>(0, cur - 10), step = -1; break;
      case NSPageDownFunctionKey: to = std::min<NSInteger>(last, cur + 10); break;
      case ' ': [self performClick:nil]; return;  // opens the menu
      default: break;
    }
    if (to != -2) {
      [self chooseIndex:[self choosableFrom:to step:step]];
      return;
    }
    if (k > ' ' && k < 0xF700 && k != 0x7F) {
      [self typeToFind:c];
      return;
    }
  }
  [super keyDown:e];
}
@end

// A Tab or Shift-Tab that reached the window unused moves the keyboard focus on or back. AppKit's own window left
// it alone: traced 2026-12-11, Tab on the sidebar went up through every view to -[NSWindow keyDown:] and the focus
// stayed put, so Tab never left the sidebar. Every window gets this, dialogs included, and any added later.
static BOOL WDTabMovesFocus(NSWindow* w, NSEvent* e) {
  NSEventModifierFlags m = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption);
  NSString* c = e.charactersIgnoringModifiers;
  if (m != 0 || c.length != 1) return NO;
  unichar k = [c characterAtIndex:0];
  BOOL shift = (e.modifierFlags & NSEventModifierFlagShift) != 0;
  if (k == NSBackTabCharacter || (k == NSTabCharacter && shift)) [w selectPreviousKeyView:nil];
  else if (k == NSTabCharacter) [w selectNextKeyView:nil];
  else return NO;
  if ([w.firstResponder isKindOfClass:[NSView class]]) {  // keep the focused control in sight
    NSView* v = (NSView*)w.firstResponder;
    [v scrollRectToVisible:v.bounds];
  }
  return YES;
}

static IMP gAlertRunHook = nullptr;  // runModal as installed below, for the smoke test to check

bool WDAlertKeyboardHookInstalled(void) {
  return gAlertRunHook && method_getImplementation(class_getInstanceMethod([NSAlert class], @selector(runModal))) == gAlertRunHook;
}

void WDInstallTabNavigation(void) {
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    SEL sel = @selector(keyDown:);
    Method m = class_getInstanceMethod([NSWindow class], sel);
    IMP original = method_getImplementation(m);
    IMP imp = imp_implementationWithBlock(^(NSWindow* w, NSEvent* e) {
      if (!WDTabMovesFocus(w, e)) ((void (*)(id, SEL, NSEvent*))original)(w, sel, e);
    });
    // NSWindow's own keyDown:, or one added to NSWindow when it only inherits NSResponder's
    if (!class_addMethod([NSWindow class], sel, imp, method_getTypeEncoding(m))) method_setImplementation(m, imp);

    // Every alert, the app's own and any added later, lets Tab reach its buttons.
    Method run = class_getInstanceMethod([NSAlert class], @selector(runModal));
    IMP runOriginal = method_getImplementation(run);
    gAlertRunHook = imp_implementationWithBlock(^NSModalResponse(NSAlert* alert) {
      WDMakeAlertButtonsFocusable(alert);
      return ((NSModalResponse(*)(id, SEL))runOriginal)(alert, @selector(runModal));
    });
    method_setImplementation(run, gAlertRunHook);
    SEL sheetSel = @selector(beginSheetModalForWindow:completionHandler:);
    Method sheet = class_getInstanceMethod([NSAlert class], sheetSel);
    IMP sheetOriginal = method_getImplementation(sheet);
    method_setImplementation(sheet, imp_implementationWithBlock(^(NSAlert* alert, NSWindow* w, void (^done)(NSModalResponse)) {
      WDMakeAlertButtonsFocusable(alert);
      ((void (*)(id, SEL, NSWindow*, void (^)(NSModalResponse)))sheetOriginal)(alert, sheetSel, w, done);
    }));
  });
}

// NSAlert makes its own buttons (a private NSButton subclass). Each becomes a same-named subclass of its own class
// that can take the keyboard focus; nothing else about it changes.
void WDMakeAlertButtonsFocusable(NSAlert* alert) {
  for (NSButton* b in alert.buttons) {
    Class base = object_getClass(b);
    NSString* baseName = NSStringFromClass(base);
    if ([baseName hasPrefix:@"NSKVONotifying_"] || [baseName hasPrefix:@"WDFocusable_"]) continue;
    NSString* name = [@"WDFocusable_" stringByAppendingString:baseName];
    Class sub = NSClassFromString(name);
    if (!sub) {
      sub = objc_allocateClassPair(base, name.UTF8String, 0);
      if (!sub) continue;
      SEL sel = @selector(canBecomeKeyView);
      const char* types = method_getTypeEncoding(class_getInstanceMethod(base, sel));
      class_addMethod(sub, sel, imp_implementationWithBlock(^BOOL(NSView* view) {
                        return WDCanTakeFocus(view);
                      }),
                      types);
      SEL accepts = @selector(acceptsFirstResponder);
      class_addMethod(sub, accepts, imp_implementationWithBlock(^BOOL(NSButton* button) {
                        return button.isEnabled;
                      }),
                      method_getTypeEncoding(class_getInstanceMethod(base, accepts)));
      objc_registerClassPair(sub);
    }
    object_setClass(b, sub);
  }
  [alert layout];
  [alert.window recalculateKeyViewLoop];
}

void WDAnnounce(NSString* text) {
  if (text.length == 0 || gQuietAnnouncements) return;
  id element = NSApp.mainWindow ?: NSApp.keyWindow ?: (id)NSApp;
  NSAccessibilityPostNotificationWithUserInfo(element, NSAccessibilityAnnouncementRequestedNotification, @{
    NSAccessibilityAnnouncementKey : text,
    NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)
  });
}

NSString* WDRadioTitle(const wd::RadioProfileInfo& p) { return NS(wd::radioTitle(p)); }

NSString* WDSignalStrengthWords(double percent) { return NS(wd::signalStrengthWords(percent)); }

// ------------------------------------------------------------------------------------------------
@implementation WDRadioChooser {
  std::string _brandsType;  // the type whose brands the Brand menu lists
  std::string _modelsKey;   // type + brand whose models the Model menu lists
  std::string _shownId;     // the radio the menus show
}

- (instancetype)init {
  if ((self = [super init])) {
    _typePopup = WDPopup(@"Type of radio", self, @selector(typeChosen:));
    _brandPopup = WDPopup(@"Brand", self, @selector(brandChosen:));
    _modelPopup = WDPopup(@"Model", self, @selector(modelChosen:));
    for (auto& type : wd::radioTypes()) {
      std::string name = type;
      for (auto& c : wd::profileCategories())
        if (c.id == type) name = c.name;
      NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:NS(name) action:nil keyEquivalent:@""];
      it.representedObject = NS(type);
      [_typePopup.menu addItem:it];
    }
  }
  return self;
}

- (NSArray<NSStackView*>*)rowsWithLabelWidth:(CGFloat)width modelRowExtra:(NSView*)extra {
  NSArray<NSString*>* labels = @[ @"Type of radio", @"Brand", @"Model" ];
  NSArray<NSPopUpButton*>* menus = @[ _typePopup, _brandPopup, _modelPopup ];
  NSMutableArray<NSStackView*>* rows = [NSMutableArray array];
  for (NSUInteger i = 0; i < 3; ++i) {
    NSTextField* l = WDLabel(labels[i], 13, NSFontWeightRegular);
    [l.widthAnchor constraintEqualToConstant:width].active = YES;
    NSMutableArray<NSView*>* views = [NSMutableArray arrayWithObjects:l, menus[i], nil];
    if (i == 2 && extra) [views addObject:extra];
    [rows addObject:WDRow(views, 12)];
  }
  return rows;
}

- (void)fillBrandsForType:(const std::string&)type {
  _brandsType = type;
  [_brandPopup.menu removeAllItems];
  for (auto& b : wd::brandsOfType(type)) {
    NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:NS(b) action:nil keyEquivalent:@""];
    it.representedObject = NS(b);
    [_brandPopup.menu addItem:it];
  }
}

- (void)fillModelsForType:(const std::string&)type brand:(const std::string&)brand {
  _modelsKey = type + "\x1F" + brand;
  [_modelPopup.menu removeAllItems];
  for (size_t i : wd::modelsOf(type, brand)) {
    const wd::RadioProfileInfo& p = wd::radioProfiles()[i];
    NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:NS(wd::modelLabel(p)) action:nil keyEquivalent:@""];
    it.representedObject = NS(p.id);
    [_modelPopup.menu addItem:it];
  }
}

static void selectRepresented(NSPopUpButton* b, NSString* value) {
  NSInteger i = [b indexOfItemWithRepresentedObject:value];
  if (i >= 0 && b.indexOfSelectedItem != i) [b selectItemAtIndex:i];
}

- (void)sync {
  if (!gCore) return;
  const std::string& id = gCore->library().settings.profileId;
  if (id == _shownId) return;
  const wd::RadioProfileInfo* p = wd::findProfile(id);
  if (!p) p = wd::findProfile(wd::kOriginalProfileId);
  if (!p) return;
  _shownId = id;
  std::string type = p->categoryId, brand = wd::brandLabel(*p);
  selectRepresented(_typePopup, NS(type));
  if (type != _brandsType) [self fillBrandsForType:type];
  selectRepresented(_brandPopup, NS(brand));
  if (type + "\x1F" + brand != _modelsKey) [self fillModelsForType:type brand:brand];
  selectRepresented(_modelPopup, NS(p->id));
}

// After a type or brand choice: once the screen reader has read the new menu value, say which radio plays.
- (void)switchedFrom:(const std::string&)before wasOriginal:(bool)wasOriginal to:(const std::string&)pid {
  _shownId.clear();  // re-check all three menus, even if the radio did not change
  [self sync];
  if (self.onChange) self.onChange();
  if (pid.empty() || (pid == before && !wasOriginal)) return;
  const wd::RadioProfileInfo* p = wd::findProfile(pid);
  if (p) WDAnnounceAfterReading(p->id == wd::kOriginalProfileId ? @"Original Sound, no radio."
                                    : [NSString stringWithFormat:@"Radio: %@.", WDRadioTitle(*p)]);
}

- (void)typeChosen:(NSPopUpButton*)sender {
  NSString* type = sender.selectedItem.representedObject;
  if (!type) return;
  std::string before = gCore->library().settings.profileId;
  bool wasOriginal = gCore->library().settings.bypass;
  std::string pid = gCore->selectCategory(STD(type));
  [self switchedFrom:before wasOriginal:wasOriginal to:pid];
}

- (void)brandChosen:(NSPopUpButton*)sender {
  NSString* brand = sender.selectedItem.representedObject;
  NSString* type = _typePopup.selectedItem.representedObject;
  if (!brand || !type) return;
  std::string before = gCore->library().settings.profileId;
  bool wasOriginal = gCore->library().settings.bypass;
  std::string pid = gCore->selectBrand(STD(type), STD(brand));
  [self switchedFrom:before wasOriginal:wasOriginal to:pid];
}

- (void)modelChosen:(NSPopUpButton*)sender {
  NSString* pid = sender.selectedItem.representedObject;
  if (!pid) return;
  bool wasOriginal = gCore->library().settings.bypass;
  gCore->selectProfile(STD(pid));
  _shownId.clear();
  [self sync];
  if (self.onChange) self.onChange();
  // the screen reader reads the chosen model itself
  if (wasOriginal && STD(pid) != wd::kOriginalProfileId) WDAnnounceAfterReading(@"Original Sound is off.");
}

@end

NSString* WDPlaysLine(const wd::RadioProfileInfo& p) {
  std::string band = wd::bandName(p.band);
  std::string t = "Plays: " + band;
  if (band.find("stereo") == std::string::npos && band.find("mono") == std::string::npos)
    t += p.stereo ? ", stereo" : ", mono";  // "FM stereo" already says it
  return NS(t + ".");
}

void WDAnnounceAfterReading(NSString* text) {
  if (text.length == 0 || gQuietAnnouncements) return;
  // Let the screen reader read the control that just changed, then say this behind it. Arrowing through a menu
  // changes it many times: only the last one is said, once the arrowing pauses.
  static unsigned generation = 0;
  unsigned mine = ++generation;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.6 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    if (gQuietAnnouncements || mine != generation) return;
    id element = NSApp.mainWindow ?: NSApp.keyWindow ?: (id)NSApp;
    NSAccessibilityPostNotificationWithUserInfo(element, NSAccessibilityAnnouncementRequestedNotification, @{
      NSAccessibilityAnnouncementKey : text,
      NSAccessibilityPriorityKey : @(NSAccessibilityPriorityMedium)
    });
  });
}

NSTextField* WDLabel(NSString* text, CGFloat size, NSFontWeight weight) {
  NSTextField* t = [NSTextField labelWithString:text ?: @""];
  t.font = [NSFont systemFontOfSize:size weight:weight];
  t.textColor = NSColor.labelColor;
  t.lineBreakMode = NSLineBreakByTruncatingTail;
  [t setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  return t;
}

NSTextField* WDSecondaryLabel(NSString* text) {
  NSTextField* t = WDLabel(text, 13, NSFontWeightRegular);
  t.textColor = NSColor.secondaryLabelColor;
  return t;
}

NSTextField* WDWrappingLabel(NSString* text, CGFloat size) {
  NSTextField* t = [NSTextField wrappingLabelWithString:text ?: @""];
  t.font = [NSFont systemFontOfSize:size];
  t.textColor = NSColor.secondaryLabelColor;
  t.selectable = NO;
  [t setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  return t;
}

NSImage* WDSymbol(NSString* name, CGFloat pointSize) {
  if (@available(macOS 11.0, *)) {
    NSImage* img = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    NSImageSymbolConfiguration* cfg = [NSImageSymbolConfiguration configurationWithPointSize:pointSize weight:NSFontWeightRegular];
    return [img imageWithSymbolConfiguration:cfg];
  }
  return nil;
}

NSButton* WDButton(NSString* title, NSString* symbol, id target, SEL action) {
  NSButton* b = [WDFocusButton buttonWithTitle:title target:target action:action];
  b.bezelStyle = NSBezelStyleRounded;
  b.controlSize = NSControlSizeLarge;
  if (symbol) {
    NSImage* img = WDSymbol(symbol, 14);
    if (img) {
      b.image = img;
      b.imagePosition = NSImageLeading;
      b.imageHugsTitle = YES;
    }
  }
  b.accessibilityLabel = title;
  return b;
}

NSButton* WDCheckbox(NSString* title, id target, SEL action) {
  NSButton* b = [WDFocusButton checkboxWithTitle:title target:target action:action];
  return b;
}

NSPopUpButton* WDPopup(NSString* accessibilityLabel, id target, SEL action) {
  NSPopUpButton* p = [[WDFocusPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  p.target = target;
  p.action = action;
  p.accessibilityLabel = accessibilityLabel;
  p.controlSize = NSControlSizeRegular;
  [p setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow forOrientation:NSLayoutConstraintOrientationHorizontal];
  return p;
}

@implementation WDKnobSlider
- (BOOL)acceptsFirstResponder {
  return self.isEnabled;
}
- (BOOL)canBecomeKeyView {
  return WDCanTakeFocus(self);
}
- (void)setValueAndNotify:(double)v {
  double step = self.step > 0 ? self.step : 1;
  v = std::max(self.minValue, std::min(self.maxValue, std::round(v / step) * step));
  if (v == self.doubleValue) return;
  self.doubleValue = v;
  [self sendAction:self.action to:self.target];
  NSAccessibilityPostNotification(self, NSAccessibilityValueChangedNotification);
}
- (void)keyDown:(NSEvent*)e {
  NSString* c = e.charactersIgnoringModifiers;
  NSEventModifierFlags m = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption);
  if (c.length == 1 && m == 0) {
    double step = self.step > 0 ? self.step : 1;
    switch ([c characterAtIndex:0]) {
      case NSRightArrowFunctionKey:
      case NSUpArrowFunctionKey: [self setValueAndNotify:self.doubleValue + step]; return;
      case NSLeftArrowFunctionKey:
      case NSDownArrowFunctionKey: [self setValueAndNotify:self.doubleValue - step]; return;
      case NSPageUpFunctionKey: [self setValueAndNotify:self.doubleValue + step * 4]; return;
      case NSPageDownFunctionKey: [self setValueAndNotify:self.doubleValue - step * 4]; return;
      case NSHomeFunctionKey: [self setValueAndNotify:self.minValue]; return;
      case NSEndFunctionKey: [self setValueAndNotify:self.maxValue]; return;
      default: break;
    }
  }
  [super keyDown:e];
}
- (BOOL)accessibilityPerformIncrement {
  [self setValueAndNotify:self.doubleValue + (self.step > 0 ? self.step : 1)];
  return YES;
}
- (BOOL)accessibilityPerformDecrement {
  [self setValueAndNotify:self.doubleValue - (self.step > 0 ? self.step : 1)];
  return YES;
}
- (NSString*)accessibilityValueDescription {
  return self.describe ? self.describe(self.doubleValue) : [NSString stringWithFormat:@"%d", (int)std::lround(self.doubleValue)];
}
@end

WDKnobSlider* WDSlider(NSString* accessibilityLabel, double min, double max, id target, SEL action) {
  WDKnobSlider* s = [WDKnobSlider sliderWithValue:min minValue:min maxValue:max target:target action:action];
  s.accessibilityLabel = accessibilityLabel;
  s.continuous = YES;
  s.step = (max - min) / 20.0;
  [s.widthAnchor constraintGreaterThanOrEqualToConstant:180].active = YES;
  return s;
}

@implementation WDTableView
- (void)keyDown:(NSEvent*)e {
  NSEventModifierFlags m = e.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagOption | NSEventModifierFlagControl);
  if (m == 0 && (e.keyCode == 36 || e.keyCode == 76) && self.onReturn) {
    self.onReturn();
    return;
  }
  if (m == 0 && (e.keyCode == 51 || e.keyCode == 117) && self.onDelete) {
    self.onDelete();
    return;
  }
  [super keyDown:e];
}
@end

NSScrollView* WDTableScroll(NSTableView* table) {
  NSScrollView* sv = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 400, 300)];
  sv.documentView = table;
  sv.hasVerticalScroller = YES;
  sv.autohidesScrollers = YES;
  sv.borderType = NSNoBorder;
  sv.translatesAutoresizingMaskIntoConstraints = NO;
  [sv setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
  [sv setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
  [sv setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
  return sv;
}

NSTableColumn* WDColumn(NSString* identifier, NSString* title, CGFloat width) {
  NSTableColumn* c = [[NSTableColumn alloc] initWithIdentifier:identifier];
  c.title = title;
  c.width = width;
  c.minWidth = 60;
  c.resizingMask = NSTableColumnUserResizingMask | NSTableColumnAutoresizingMask;
  return c;
}

@interface WDFlippedView : NSView
@end
@implementation WDFlippedView
- (BOOL)isFlipped {
  return YES;
}
@end

NSView* WDFlippedDocument(NSScrollView* scroll, NSView* content) {
  WDFlippedView* doc = [[WDFlippedView alloc] initWithFrame:NSZeroRect];
  doc.translatesAutoresizingMaskIntoConstraints = NO;
  content.translatesAutoresizingMaskIntoConstraints = NO;
  [doc addSubview:content];
  scroll.documentView = doc;
  NSClipView* clip = scroll.contentView;
  [NSLayoutConstraint activateConstraints:@[
    [content.leadingAnchor constraintEqualToAnchor:doc.leadingAnchor],
    [content.trailingAnchor constraintEqualToAnchor:doc.trailingAnchor],
    [content.topAnchor constraintEqualToAnchor:doc.topAnchor],
    [content.bottomAnchor constraintEqualToAnchor:doc.bottomAnchor],
    [doc.leadingAnchor constraintEqualToAnchor:clip.leadingAnchor],
    [doc.trailingAnchor constraintEqualToAnchor:clip.trailingAnchor],
    [doc.topAnchor constraintEqualToAnchor:clip.topAnchor],
  ]];
  return doc;
}

NSTextField* WDPageTitle(NSString* text) {
  NSTextField* t = WDLabel(text, 22, NSFontWeightSemibold);
  return t;
}

NSStackView* WDRow(NSArray<NSView*>* views, CGFloat spacing) {
  NSStackView* s = [NSStackView stackViewWithViews:views];
  s.orientation = NSUserInterfaceLayoutOrientationHorizontal;
  s.alignment = NSLayoutAttributeCenterY;
  s.spacing = spacing;
  return s;
}

NSStackView* WDStack(NSArray<NSView*>* views, CGFloat spacing) {
  NSStackView* s = [NSStackView stackViewWithViews:views];
  s.orientation = NSUserInterfaceLayoutOrientationVertical;
  s.alignment = NSLayoutAttributeLeading;
  s.spacing = spacing;
  return s;
}

@interface WDCardView : NSView
@end
@implementation WDCardView
- (BOOL)wantsUpdateLayer {
  return YES;
}
- (void)updateLayer {
  self.layer.backgroundColor = [NSColor.controlBackgroundColor colorWithAlphaComponent:0.9].CGColor;
  self.layer.borderColor = NSColor.separatorColor.CGColor;
}
@end

NSView* WDCard(NSView* content) {
  WDCardView* card = [[WDCardView alloc] initWithFrame:NSZeroRect];
  card.wantsLayer = YES;
  card.layer.cornerRadius = 12;
  card.layer.borderWidth = 1;
  content.translatesAutoresizingMaskIntoConstraints = NO;
  [card addSubview:content];
  [NSLayoutConstraint activateConstraints:@[
    [content.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:16],
    [content.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-16],
    [content.topAnchor constraintEqualToAnchor:card.topAnchor constant:16],
    [content.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-16],
  ]];
  return card;
}

static NSCache* faviconCache() {
  static NSCache* c;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    c = [NSCache new];
    c.countLimit = 400;
  });
  return c;
}

// Logos load on their own small queue so they never hold up station searches.
static NSOperationQueue* faviconQueue() {
  static NSOperationQueue* q;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    q = [NSOperationQueue new];
    q.maxConcurrentOperationCount = 4;
    q.qualityOfService = NSQualityOfServiceUtility;
  });
  return q;
}

void WDLoadFavicon(const std::string& url, NSImageView* view, NSImage* fallback) {
  static NSMutableDictionary<NSString*, NSHashTable<NSImageView*>*>* waiting;
  if (!waiting) waiting = [NSMutableDictionary new];
  view.image = fallback;
  if (url.empty() || !(wd::startsWith(url, "http://") || wd::startsWith(url, "https://"))) {
    view.identifier = nil;
    return;
  }
  NSString* key = NS(url);
  view.identifier = key;  // which logo this view is waiting for
  id cached = [faviconCache() objectForKey:key];
  if (cached == (id)NSNull.null) return;  // failed before: keep the fallback
  if (cached) {
    view.image = cached;
    return;
  }
  NSHashTable<NSImageView*>* views = waiting[key];
  if (views) {
    [views addObject:view];
    return;
  }
  views = [NSHashTable weakObjectsHashTable];
  [views addObject:view];
  waiting[key] = views;
  std::string u = url;
  [faviconQueue() addOperationWithBlock:^{
    wd::HttpRequest req;
    req.url = u;
    req.connectTimeoutMs = 5000;
    req.readTimeoutMs = 6000;
    std::string body, err;
    NSImage* img = nil;
    if (wd::httpFetch(req, body, err, 1u << 20) && !body.empty()) {
      img = [[NSImage alloc] initWithData:[NSData dataWithBytes:body.data() length:body.size()]];
      if (img && (img.size.width < 8 || img.size.height < 8)) img = nil;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      [faviconCache() setObject:img ?: (id)NSNull.null forKey:key];
      NSHashTable<NSImageView*>* list = waiting[key];
      [waiting removeObjectForKey:key];
      if (!img) return;
      for (NSImageView* v in list)
        if ([v.identifier isEqualToString:key]) v.image = img;
    });
  }];
}

// ------------------------------------------------------------------------------------------------
@implementation WDFacets {
  std::vector<wd::Facet> _countries, _genres, _languages;
  NSMutableDictionary<NSString*, NSNumber*>* _states;
  std::vector<std::vector<wd::Facet>> _stateLists;
}

+ (instancetype)shared {
  static WDFacets* f;
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    f = [WDFacets new];
  });
  return f;
}

- (void)load:(int)which done:(void (^)(const std::vector<wd::Facet>&, NSString*))done {
  std::vector<wd::Facet>* cache = which == 0 ? &_countries : which == 1 ? &_genres : &_languages;
  if (!cache->empty()) {
    done(*cache, nil);
    return;
  }
  auto list = std::make_shared<std::vector<wd::Facet>>();
  auto err = std::make_shared<std::string>();
  auto ok = std::make_shared<bool>(false);
  wd::Directory* d = &gCore->directory();
  gCore->runAsync(
      [d, which, list, err, ok] {
        if (which == 0) *ok = d->countries(*list, *err);
        else if (which == 1) *ok = d->tags(*list, *err, 400);
        else *ok = d->languages(*list, *err);
      },
      [self, which, list, err, ok, done, cache] {
        if (*ok) *cache = *list;
        done(*list, *ok ? nil : NS(*err));
        (void)self;
        (void)which;
      });
}

- (void)countries:(void (^)(const std::vector<wd::Facet>&, NSString*))done {
  [self load:0 done:done];
}
- (void)genres:(void (^)(const std::vector<wd::Facet>&, NSString*))done {
  [self load:1 done:done];
}
- (void)languages:(void (^)(const std::vector<wd::Facet>&, NSString*))done {
  [self load:2 done:done];
}

- (void)statesFor:(NSString*)countryCode done:(void (^)(const std::vector<wd::Facet>&, NSString*))done {
  if (!_states) _states = [NSMutableDictionary new];
  NSNumber* idx = _states[countryCode];
  if (idx) {
    done(_stateLists[(size_t)idx.integerValue], nil);
    return;
  }
  auto list = std::make_shared<std::vector<wd::Facet>>();
  auto err = std::make_shared<std::string>();
  auto ok = std::make_shared<bool>(false);
  std::string cc = STD(countryCode);
  wd::Directory* d = &gCore->directory();
  gCore->runAsync([d, cc, list, err, ok] { *ok = d->states(cc, *list, *err); },
                  [self, countryCode, list, err, ok, done] {
                    if (*ok) {
                      self->_stateLists.push_back(*list);
                      self->_states[countryCode] = @(self->_stateLists.size() - 1);
                    }
                    done(*list, *ok ? nil : NS(*err));
                  });
}
@end
