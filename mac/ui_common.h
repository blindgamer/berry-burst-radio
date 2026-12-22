// Berry Burst Radio for Mac — shared UI helpers and page declarations (Objective-C++, AppKit).
#pragma once
#import <Cocoa/Cocoa.h>

#include <string>
#include <vector>

#include "app_core.h"

extern wd::AppCore* gCore;

// ---- strings ----
static inline NSString* NS(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
static inline std::string STD(NSString* s) { return s ? std::string(s.UTF8String ?: "") : std::string(); }

// ---- announcements through VoiceOver / TurnOver ----
void WDAnnounce(NSString* text);
void WDAnnounceAfterReading(NSString* text);  // queued behind what the screen reader is reading
NSString* WDRadioTitle(const wd::RadioProfileInfo& p);  // "Name (era)"
NSString* WDPlaysLine(const wd::RadioProfileInfo& p);   // "Plays: AM, mono." / "Plays: FM stereo."
extern bool gQuietAnnouncements;  // test runs: say nothing

// ---- control factories (all named for screen readers) ----
NSTextField* WDLabel(NSString* text, CGFloat size, NSFontWeight weight);
NSTextField* WDSecondaryLabel(NSString* text);
NSTextField* WDWrappingLabel(NSString* text, CGFloat size);
NSButton* WDButton(NSString* title, NSString* symbol, id target, SEL action);
NSButton* WDCheckbox(NSString* title, id target, SEL action);
NSPopUpButton* WDPopup(NSString* accessibilityLabel, id target, SEL action);

// Every control takes the keyboard focus with Tab and Shift-Tab whatever the Mac's Keyboard navigation setting
// says. With that setting off, AppKit leaves buttons, menus and sliders out of Tab, and TurnOver's log showed Tab
// stuck between the sidebar and the Volume slider, never reaching the radio menus (2026-12-11).
@interface WDFocusButton : NSButton  // push buttons and checkboxes; Space presses
@end
// A pop-up menu that works like a Windows combo box from the keyboard: the arrow keys, Home, End, Page Up and
// Page Down choose at once (sending the action, so the sound changes as you arrow), typing jumps to a matching
// item, and Space or Option-Down opens the menu.
@interface WDFocusPopUpButton : NSPopUpButton
@end
// Alert buttons (NSAlert makes its own): let Tab reach them too. Every alert gets this as it is shown (see below).
void WDMakeAlertButtonsFocusable(NSAlert* alert);
// Every window in the app, dialogs and any added later, moves the focus with a Tab or Shift-Tab that no control
// used, and every alert's buttons can take the focus. Call once at launch.
void WDInstallTabNavigation(void);
bool WDAlertKeyboardHookInstalled(void);  // test runs: alerts get focusable buttons as they are shown
// A slider that moves in fixed steps with the arrow keys (and VoiceOver/TurnOver increments)
// and can describe its value in words ("85 percent, strong signal").
@interface WDKnobSlider : NSSlider
@property double step;
@property(copy) NSString* (^describe)(double value);
- (void)setValueAndNotify:(double)v;
@end
WDKnobSlider* WDSlider(NSString* accessibilityLabel, double min, double max, id target, SEL action);
NSString* WDSignalStrengthWords(double percent);  // "85 percent, strong signal"

// The Type of radio, Brand and Model menus (Now Playing and the Radio Sound page). Choosing any one switches
// the sound at once: a type or a brand goes to the model last used there, else its first model; then it says
// which radio is playing.
@interface WDRadioChooser : NSObject
@property(readonly) NSPopUpButton* typePopup;
@property(readonly) NSPopUpButton* brandPopup;
@property(readonly) NSPopUpButton* modelPopup;
@property(copy) void (^onChange)(void);  // after a choice here changed the sound
// Three rows: label + menu; `extra` (if any) goes at the end of the Model row.
- (NSArray<NSStackView*>*)rowsWithLabelWidth:(CGFloat)width modelRowExtra:(NSView*)extra;
- (void)sync;  // show the core's current radio (cheap when nothing changed)
@end

// A table where Return runs onReturn and Delete runs onDelete.
@interface WDTableView : NSTableView
@property(copy) void (^onReturn)(void);
@property(copy) void (^onDelete)(void);
@end
NSScrollView* WDTableScroll(NSTableView* table);
NSTableColumn* WDColumn(NSString* identifier, NSString* title, CGFloat width);
NSView* WDFlippedDocument(NSScrollView* scroll, NSView* content);  // content pinned to the top, full width
NSTextField* WDPageTitle(NSString* text);
NSStackView* WDRow(NSArray<NSView*>* views, CGFloat spacing);
NSStackView* WDStack(NSArray<NSView*>* views, CGFloat spacing);  // vertical
NSView* WDCard(NSView* content);  // rounded panel behind content
void WDLoadFavicon(const std::string& url, NSImageView* view, NSImage* fallback);
NSImage* WDSymbol(NSString* name, CGFloat pointSize);

// ---- pages ----
@protocol WDPage <NSObject>
- (void)pageDidAppear;      // refresh data (does not move focus)
- (void)focusFirstControl;  // put keyboard focus on the page's first useful control
- (void)tick;              // ~4 times a second while visible
- (void)libraryChanged;    // favorites / recents changed
@optional
- (BOOL)selectedStation:(wd::Station*)out;  // station selected in this page's list, if any
@end

@interface WDNowPlayingPage : NSViewController <WDPage>
@end

typedef NS_ENUM(NSInteger, WDListMode) {
  WDListFavorites,
  WDListRecent,
  WDListSearch,
  WDListPopular,
  WDListTrending,
  WDListNear,
  WDListHD,
  WDListInternet,  // internet-only stations, by genre
  WDListCountries,
  WDListGenres,
  WDListLanguages,
};

@interface WDStationListPage : NSViewController <WDPage, NSTableViewDataSource, NSTableViewDelegate, NSMenuDelegate>
- (instancetype)initWithMode:(WDListMode)mode title:(NSString*)title;
- (void)focusSearchField;
@end

@interface WDSoundPage : NSViewController <WDPage>
@end

@interface WDSettingsPage : NSViewController <WDPage>
@end

// ---- app-wide actions the pages call ----
@interface WDAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate, NSOutlineViewDataSource, NSOutlineViewDelegate, NSMenuItemValidation>
- (void)showPageId:(NSString*)pageId;
- (void)playStation:(const wd::Station&)s;
- (void)showDetailsFor:(const wd::Station&)s;
- (void)renameFavoriteAtIndex:(NSInteger)index;
- (void)refreshSoundMenus;
@end

extern WDAppDelegate* gApp;

// Shared directory facets (countries, genres, languages, states), loaded once.
@interface WDFacets : NSObject
+ (instancetype)shared;
- (void)countries:(void (^)(const std::vector<wd::Facet>& list, NSString* error))done;
- (void)genres:(void (^)(const std::vector<wd::Facet>& list, NSString* error))done;
- (void)languages:(void (^)(const std::vector<wd::Facet>& list, NSString* error))done;
- (void)statesFor:(NSString*)countryCode done:(void (^)(const std::vector<wd::Facet>& list, NSString* error))done;
@end
