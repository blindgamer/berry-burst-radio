// Berry Burst Radio for Mac — station lists: Favorites, Recently Played, Search, Popular Worldwide,
// Trending Now, Near Me, HD Radio, Internet Radio, Countries, Genres and Languages.
#import "ui_common.h"

#include <memory>
#include <set>

#include "catalog.h"

static NSStackView* labeled(NSString* label, NSView* control) {
  NSTextField* l = WDLabel(label, 13, NSFontWeightRegular);
  return WDRow(@[ l, control ], 8);
}

static NSPopUpButton* filterPopup(NSString* name, id target, SEL action) {
  NSPopUpButton* p = WDPopup(name, target, action);
  [p.widthAnchor constraintLessThanOrEqualToConstant:240].active = YES;
  [p.widthAnchor constraintGreaterThanOrEqualToConstant:150].active = YES;
  return p;
}

// Fills a popup with an optional "any" item (no represented object) and the facets.
static void fillPopup(NSPopUpButton* p, NSString* anyTitle, const std::vector<wd::Facet>& list, BOOL useCode, NSString* select) {
  [p removeAllItems];
  if (anyTitle) [p.menu addItem:[[NSMenuItem alloc] initWithTitle:anyTitle action:nil keyEquivalent:@""]];
  for (auto& f : list) {
    std::string v = useCode ? f.code : f.name;
    if (v.empty()) continue;
    NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:NS(f.display.empty() ? f.name : f.display) action:nil keyEquivalent:@""];
    it.representedObject = NS(v);
    [p.menu addItem:it];
  }
  NSInteger idx = select.length ? [p indexOfItemWithRepresentedObject:select] : -1;
  [p selectItemAtIndex:idx >= 0 ? idx : 0];
}

static NSString* countPhrase(size_t n) {
  return n == 1 ? @"1 station" : [NSString stringWithFormat:@"%@ stations", [NSNumberFormatter localizedStringFromNumber:@(n)
                                                                                               numberStyle:NSNumberFormatterDecimalStyle]];
}

@implementation WDStationListPage {
  WDListMode _mode;
  NSString* _pageTitle;
  NSTextField* _subtitle;
  NSButton* _retry;
  // filters
  NSSearchField* _nameField;
  NSPopUpButton* _country;
  NSPopUpButton* _state;
  NSPopUpButton* _genre;
  NSPopUpButton* _language;
  NSPopUpButton* _sort;
  NSButton* _hdOnly;
  NSStackView* _stateRow;
  BOOL _filtersFilled;
  NSString* _stateCountry;
  // facets (Countries, Genres, Languages)
  NSSearchField* _facetFilter;
  WDTableView* _facetTable;
  std::vector<wd::Facet> _facets;
  std::vector<size_t> _facetRows;
  BOOL _facetsLoading;
  std::string _chosenFacet;  // name (or code for countries) of the facet whose stations are shown
  // stations
  WDTableView* _table;
  std::vector<wd::Station> _stations;
  std::vector<std::string> _notes;
  NSButton* _play;
  NSButton* _fav;
  NSButton* _details;
  NSButton* _more;
  NSButton* _up;
  NSButton* _down;
  NSButton* _rename;
  NSButton* _remove;
  NSButton* _addAddress;
  NSButton* _clear;
  // loading
  int _generation;
  BOOL _loadedOnce;
  BOOL _loading;
  BOOL _failed;
  BOOL _mayHaveMore;
  wd::SearchQuery _lastQuery;
}

- (instancetype)initWithMode:(WDListMode)mode title:(NSString*)title {
  if ((self = [super initWithNibName:nil bundle:nil])) {
    _mode = mode;
    _pageTitle = title;
  }
  return self;
}

- (BOOL)isFacetMode {
  return _mode == WDListCountries || _mode == WDListGenres || _mode == WDListLanguages || _mode == WDListInternet;
}
- (BOOL)isLibraryMode {
  return _mode == WDListFavorites || _mode == WDListRecent;
}

// ------------------------------------------------------------------------------------------------
#pragma mark Layout

- (void)loadView {
  NSView* root = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 820, 620)];
  __weak WDStationListPage* ws = self;

  NSTextField* title = WDPageTitle(_pageTitle);
  _subtitle = WDWrappingLabel(@"", 13);
  [_subtitle.widthAnchor constraintLessThanOrEqualToConstant:620].active = YES;
  _retry = WDButton(@"Try Again", @"arrow.clockwise", self, @selector(retry:));
  _retry.controlSize = NSControlSizeRegular;
  _retry.hidden = YES;
  NSStackView* subRow = WDRow(@[ _subtitle, _retry ], 12);
  NSMutableArray<NSView*>* header = [NSMutableArray arrayWithObjects:title, subRow, nil];

  switch (_mode) {
    case WDListSearch: {
      _nameField = [NSSearchField new];
      _nameField.placeholderString = @"Station name";
      _nameField.accessibilityLabel = @"Station name";
      _nameField.sendsWholeSearchString = YES;
      _nameField.target = self;
      _nameField.action = @selector(search:);
      [_nameField.widthAnchor constraintEqualToConstant:340].active = YES;
      NSButton* go = WDButton(@"Search", nil, self, @selector(search:));
      go.controlSize = NSControlSizeRegular;
      _country = filterPopup(@"Country", self, @selector(countryChanged:));
      _state = filterPopup(@"State or region", self, @selector(filterChanged:));
      _genre = filterPopup(@"Genre", self, @selector(filterChanged:));
      _language = filterPopup(@"Language", self, @selector(filterChanged:));
      _sort = filterPopup(@"Sort by", self, @selector(filterChanged:));
      NSArray* sorts = @[ @"Most popular", @"Trending now", @"Most votes", @"Name", @"Recently updated", @"Best quality" ];
      for (NSUInteger i = 0; i < sorts.count; ++i) {
        NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:sorts[i] action:nil keyEquivalent:@""];
        it.tag = (NSInteger)i;  // SearchQuery::Order
        [_sort.menu addItem:it];
      }
      _hdOnly = WDCheckbox(@"Only HD Radio stations", self, @selector(filterChanged:));
      fillPopup(_country, @"Any country", {}, YES, nil);
      fillPopup(_state, @"Any state or region", {}, NO, nil);
      fillPopup(_genre, @"Any genre", {}, NO, nil);
      fillPopup(_language, @"Any language", {}, NO, nil);
      _state.enabled = NO;
      [header addObject:WDRow(@[ _nameField, go ], 10)];
      [header addObject:WDRow(@[ labeled(@"Country", _country), labeled(@"State or region", _state) ], 20)];
      [header addObject:WDRow(@[ labeled(@"Genre", _genre), labeled(@"Language", _language) ], 20)];
      [header addObject:WDRow(@[ labeled(@"Sort by", _sort), _hdOnly ], 20)];
      break;
    }
    case WDListNear: {
      _country = filterPopup(@"Country", self, @selector(countryChanged:));
      _state = filterPopup(@"State or region", self, @selector(filterChanged:));
      fillPopup(_country, @"Loading countries…", {}, YES, nil);
      fillPopup(_state, @"Whole country", {}, NO, nil);
      _state.enabled = NO;
      [header addObject:WDRow(@[ labeled(@"Country", _country), labeled(@"State or region", _state) ], 20)];
      break;
    }
    case WDListHD: {
      _state = filterPopup(@"State", self, @selector(filterChanged:));
      fillPopup(_state, @"All states", {}, NO, nil);
      [header addObject:labeled(@"State", _state)];
      break;
    }
    case WDListCountries: {
      _state = filterPopup(@"State or region", self, @selector(filterChanged:));
      fillPopup(_state, @"Whole country", {}, NO, nil);
      _stateRow = labeled(@"State or region", _state);
      _stateRow.hidden = YES;
      break;
    }
    default: break;
  }

  NSStackView* headerStack = WDStack(header, 10);
  [headerStack setCustomSpacing:4 afterView:title];
  headerStack.translatesAutoresizingMaskIntoConstraints = NO;
  [root addSubview:headerStack];

  // Station table
  _table = [[WDTableView alloc] initWithFrame:NSZeroRect];
  [_table addTableColumn:WDColumn(@"name", @"Name", 280)];
  [_table addTableColumn:WDColumn(@"location", @"Location", 200)];
  [_table addTableColumn:WDColumn(@"genre", @"Genre", 170)];
  if (_mode == WDListFavorites) [_table addTableColumn:WDColumn(@"note", @"Note", 200)];
  else [_table addTableColumn:WDColumn(@"quality", @"Quality", 130)];
  _table.dataSource = self;
  _table.delegate = self;
  _table.rowHeight = 28;
  _table.usesAlternatingRowBackgroundColors = YES;
  _table.allowsMultipleSelection = NO;
  _table.columnAutoresizingStyle = NSTableViewUniformColumnAutoresizingStyle;
  if (@available(macOS 11.0, *)) _table.style = NSTableViewStyleFullWidth;
  _table.target = self;
  _table.doubleAction = @selector(rowDoubleClicked:);
  _table.accessibilityLabel = _mode == WDListFavorites ? @"Favorites" : _mode == WDListRecent ? @"Recently played" : @"Stations";
  _table.onReturn = ^{
    [ws playSelected:nil];
  };
  if (_mode == WDListFavorites)
    _table.onDelete = ^{
      [ws removeSelected:nil];
    };
  NSMenu* menu = [NSMenu new];
  menu.delegate = self;
  _table.menu = menu;
  NSScrollView* tableScroll = WDTableScroll(_table);

  // Buttons under the table
  _play = WDButton(@"Play", @"play.fill", self, @selector(playSelected:));
  _fav = WDButton(@"Add to Favorites", @"heart", self, @selector(toggleFavSelected:));
  _details = WDButton(@"Details…", @"info.circle", self, @selector(detailsSelected:));
  NSMutableArray<NSView*>* buttons = [NSMutableArray arrayWithObjects:_play, _fav, _details, nil];
  if (_mode == WDListFavorites) {
    _fav.hidden = YES;  // Remove is right there
    _up = WDButton(@"Move Up", @"arrow.up", self, @selector(moveUp:));
    _down = WDButton(@"Move Down", @"arrow.down", self, @selector(moveDown:));
    _rename = WDButton(@"Rename…", @"pencil", self, @selector(renameSelected:));
    _remove = WDButton(@"Remove", @"trash", self, @selector(removeSelected:));
    [buttons addObjectsFromArray:@[ _up, _down, _rename, _remove ]];
  } else if (_mode == WDListRecent) {
    _clear = WDButton(@"Clear History", @"xmark.circle", self, @selector(clearHistory:));
    [buttons addObject:_clear];
  } else {
    _more = WDButton(@"Show More", @"ellipsis.circle", self, @selector(showMore:));
    _more.hidden = YES;
    [buttons addObject:_more];
  }
  for (NSButton* b in buttons) b.controlSize = NSControlSizeRegular;
  NSStackView* buttonRow = WDRow(buttons, 8);

  NSMutableArray<NSView*>* stationViews = [NSMutableArray array];
  if (_stateRow) [stationViews addObject:_stateRow];
  [stationViews addObjectsFromArray:@[ tableScroll, buttonRow ]];
  if (_mode == WDListFavorites) {  // a stream the lists don't have, such as your own station
    _addAddress = WDButton(@"Add Station by Address\u2026", @"plus.circle", gApp, NSSelectorFromString(@"addStationByAddress:"));
    _addAddress.controlSize = NSControlSizeRegular;
    [stationViews addObject:_addAddress];
  }
  NSStackView* stations = WDStack(stationViews, 12);
  stations.distribution = NSStackViewDistributionFill;
  stations.translatesAutoresizingMaskIntoConstraints = NO;
  [root addSubview:stations];
  [tableScroll.widthAnchor constraintEqualToAnchor:stations.widthAnchor].active = YES;

  NSLayoutXAxisAnchor* stationsLeading = root.leadingAnchor;
  CGFloat stationsInset = 24;
  if ([self isFacetMode]) {
    NSString* kind = _mode == WDListCountries ? @"countries" : _mode == WDListLanguages ? @"languages" : @"genres";
    _facetFilter = [NSSearchField new];
    _facetFilter.placeholderString = [@"Filter " stringByAppendingString:kind];
    _facetFilter.accessibilityLabel = [@"Filter " stringByAppendingString:kind];
    _facetFilter.sendsSearchStringImmediately = YES;
    _facetFilter.target = self;
    _facetFilter.action = @selector(facetFilterChanged:);
    _facetTable = [[WDTableView alloc] initWithFrame:NSZeroRect];
    NSString* colTitle = _mode == WDListCountries ? @"Country" : _mode == WDListLanguages ? @"Language" : @"Genre";
    [_facetTable addTableColumn:WDColumn(@"facet", colTitle, 160)];
    [_facetTable addTableColumn:WDColumn(@"count", @"Stations", 70)];
    _facetTable.dataSource = self;
    _facetTable.delegate = self;
    _facetTable.rowHeight = 24;
    _facetTable.allowsMultipleSelection = NO;
    _facetTable.columnAutoresizingStyle = NSTableViewFirstColumnOnlyAutoresizingStyle;
    if (@available(macOS 11.0, *)) _facetTable.style = NSTableViewStyleFullWidth;
    _facetTable.accessibilityLabel = _mode == WDListInternet ? @"Internet Radio genres" : _pageTitle;  // as on Windows
    _facetTable.onReturn = ^{
      [ws facetChosenNowAndFocusStations:YES];
    };
    NSScrollView* facetScroll = WDTableScroll(_facetTable);
    NSStackView* facets = WDStack(@[ _facetFilter, facetScroll ], 8);
    facets.distribution = NSStackViewDistributionFill;
    facets.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:facets];
    [NSLayoutConstraint activateConstraints:@[
      [facets.topAnchor constraintEqualToAnchor:headerStack.bottomAnchor constant:16],
      [facets.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:24],
      [facets.widthAnchor constraintEqualToConstant:250],
      [facets.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-16],
      [_facetFilter.widthAnchor constraintEqualToAnchor:facets.widthAnchor],
      [facetScroll.widthAnchor constraintEqualToAnchor:facets.widthAnchor],
    ]];
    stationsLeading = facets.trailingAnchor;
    stationsInset = 20;
  }
  [NSLayoutConstraint activateConstraints:@[
    [headerStack.topAnchor constraintEqualToAnchor:root.topAnchor constant:20],
    [headerStack.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:24],
    [headerStack.trailingAnchor constraintLessThanOrEqualToAnchor:root.trailingAnchor constant:-24],
    [stations.topAnchor constraintEqualToAnchor:headerStack.bottomAnchor constant:16],
    [stations.leadingAnchor constraintEqualToAnchor:stationsLeading constant:stationsInset],
    [stations.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-24],
    [stations.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-16],
  ]];
  self.view = root;
  [self updateButtons];
}

// ------------------------------------------------------------------------------------------------
#pragma mark Page protocol

- (void)pageDidAppear {
  if ([self isLibraryMode]) {
    [self reloadFromLibrary];
    return;
  }
  [self fillFiltersIfNeeded];
  if ([self isFacetMode]) {
    [self loadFacetsIfNeeded];
    return;
  }
  if (!_loadedOnce && !_loading) {
    if (_mode == WDListPopular || _mode == WDListTrending || _mode == WDListHD) [self load:NO];
    else if (_mode == WDListSearch)
      [self setSubtitle:@"Type a station name, or choose a country, genre or language, then press Return or Search."];
  }
  [self updateButtons];
}

- (void)focusFirstControl {
  NSWindow* w = self.view.window;
  if (_mode == WDListSearch) {
    [w makeFirstResponder:_nameField];
  } else if ([self isFacetMode]) {
    [w makeFirstResponder:_facetTable];
  } else {
    [w makeFirstResponder:_table];
    if (_table.selectedRow < 0 && _table.numberOfRows > 0)
      [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
  }
}

- (void)tick {
}

- (void)libraryChanged {
  if ([self isLibraryMode]) [self reloadFromLibrary];
  else [self updateButtons];
}

- (void)focusSearchField {
  if (_nameField) [self.view.window makeFirstResponder:_nameField];
}

- (BOOL)selectedStation:(wd::Station*)out {
  // Only while the keyboard is in this list; otherwise Station menu commands mean the playing station.
  if (self.view.window.firstResponder != _table) return NO;
  NSInteger r = _table.selectedRow;
  if (r < 0 || r >= (NSInteger)_stations.size()) return NO;
  *out = _stations[(size_t)r];
  return YES;
}

// ------------------------------------------------------------------------------------------------
#pragma mark Loading

- (void)setSubtitle:(NSString*)text {
  if (![_subtitle.stringValue isEqualToString:text]) _subtitle.stringValue = text;
}

- (void)fillFiltersIfNeeded {
  if (_filtersFilled) return;
  _filtersFilled = YES;
  __weak WDStationListPage* ws = self;
  if (_mode == WDListSearch) {
    [[WDFacets shared] countries:^(const std::vector<wd::Facet>& list, NSString* error) {
      WDStationListPage* s = ws;
      if (s && !error) fillPopup(s->_country, @"Any country", list, YES, nil);
    }];
    [[WDFacets shared] genres:^(const std::vector<wd::Facet>& list, NSString* error) {
      WDStationListPage* s = ws;
      if (s && !error) fillPopup(s->_genre, @"Any genre", list, NO, nil);
    }];
    [[WDFacets shared] languages:^(const std::vector<wd::Facet>& list, NSString* error) {
      WDStationListPage* s = ws;
      if (s && !error) fillPopup(s->_language, @"Any language", list, NO, nil);
    }];
  } else if (_mode == WDListNear) {
    NSString* home = NS(gCore->homeCountry());
    NSString* homeState = NS(gCore->library().settings.homeState);
    [self setSubtitle:@"Loading…"];
    [[WDFacets shared] countries:^(const std::vector<wd::Facet>& list, NSString* error) {
      WDStationListPage* s = ws;
      if (!s) return;
      if (error) {
        s->_filtersFilled = NO;
        s->_failed = YES;
        [s setSubtitle:[NSString stringWithFormat:@"Couldn't load the list of countries: %@", error]];
        s->_retry.hidden = NO;
        return;
      }
      fillPopup(s->_country, nil, list, YES, home);
      [s fillStatesFor:NS(STD(s->_country.selectedItem.representedObject))
                select:homeState
                  then:^{
                    [ws load:NO];
                  }];
    }];
  } else if (_mode == WDListHD) {
    [self fillStatesFor:@"US" select:nil then:nil];
  }
}

// Fills the State popup for a country; `then` runs when it is ready (also when there are no states).
- (void)fillStatesFor:(NSString*)cc select:(NSString*)want then:(void (^)(void))then {
  if (!_state) {
    if (then) then();
    return;
  }
  _stateCountry = cc;
  NSString* any = _mode == WDListHD ? @"All states" : _mode == WDListSearch ? @"Any state or region" : @"Whole country";
  if (cc.length == 0) {
    fillPopup(_state, any, {}, NO, nil);
    _state.enabled = NO;
    if (_stateRow) _stateRow.hidden = YES;
    if (then) then();
    return;
  }
  fillPopup(_state, any, {}, NO, nil);
  _state.enabled = NO;
  __weak WDStationListPage* ws = self;
  [[WDFacets shared] statesFor:cc
                          done:^(const std::vector<wd::Facet>& list, NSString* error) {
                            WDStationListPage* s = ws;
                            if (!s || ![s->_stateCountry isEqualToString:cc]) return;
                            fillPopup(s->_state, any, list, NO, want);
                            s->_state.enabled = !list.empty();
                            if (s->_stateRow) s->_stateRow.hidden = list.empty();
                            if (then) then();
                          }];
}

- (wd::SearchQuery)queryFromControls {
  wd::SearchQuery q;
  const auto& set = gCore->library().settings;
  q.hideBroken = set.hideBroken;
  q.playableOnly = set.playableOnly;
  switch (_mode) {
    case WDListSearch:
      q.name = STD([_nameField.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet]);
      q.countryCode = STD(_country.selectedItem.representedObject);
      q.state = STD(_state.selectedItem.representedObject);
      q.tag = STD(_genre.selectedItem.representedObject);
      q.language = STD(_language.selectedItem.representedObject);
      q.hdRadioOnly = _hdOnly.state == NSControlStateValueOn;
      q.order = (wd::SearchQuery::Order)std::max<NSInteger>(0, _sort.selectedItem.tag);
      break;
    case WDListPopular: q.order = wd::SearchQuery::Order::Popular; break;
    case WDListTrending: q.order = wd::SearchQuery::Order::Trending; break;
    case WDListNear:
      q.countryCode = STD(_country.selectedItem.representedObject);
      q.state = STD(_state.selectedItem.representedObject);
      break;
    case WDListHD:
      q.hdRadioOnly = true;
      q.countryCode = "US";
      q.state = STD(_state.selectedItem.representedObject);
      break;
    case WDListCountries:
      q.countryCode = _chosenFacet;
      q.state = STD(_state.selectedItem.representedObject);
      break;
    case WDListGenres: q.tag = _chosenFacet; break;
    case WDListInternet:
      q.internetOnly = true;
      q.tag = _chosenFacet == "*" ? std::string() : _chosenFacet;
      break;
    case WDListLanguages: q.language = _chosenFacet; break;
    default: break;
  }
  return q;
}

- (void)load:(BOOL)append {
  if ([self isLibraryMode]) return;
  wd::SearchQuery q = append ? _lastQuery : [self queryFromControls];
  if (append) q.offset += q.limit;
  if ([self isFacetMode] && _chosenFacet.empty()) return;
  _lastQuery = q;
  _loadedOnce = YES;
  _loading = YES;
  _failed = NO;
  int gen = ++_generation;
  _retry.hidden = YES;
  _more.hidden = YES;
  [self setSubtitle:append ? @"Loading more stations…" : @"Loading stations…"];
  if (!append) {
    _stations.clear();
    [_table reloadData];
    [self updateButtons];
  }
  auto out = std::make_shared<std::vector<wd::Station>>();
  auto err = std::make_shared<std::string>();
  auto ok = std::make_shared<bool>(false);
  auto more = std::make_shared<bool>(false);
  wd::Directory* d = &gCore->directory();
  __weak WDStationListPage* ws = self;
  gCore->runAsync([d, q, out, err, ok, more] { *ok = d->search(q, *out, *err, more.get()); },
                  [ws, gen, out, err, ok, more, append, q] {
                    [ws finishLoad:gen ok:*ok stations:*out error:*err append:append query:q more:*more];
                  });
}

- (void)finishLoad:(int)gen
                ok:(BOOL)ok
          stations:(const std::vector<wd::Station>&)list
             error:(const std::string&)err
            append:(BOOL)append
             query:(const wd::SearchQuery&)q
              more:(bool)more {
  if (gen != _generation) return;  // a newer request replaced this one
  _loading = NO;
  BOOL visible = self.view.window != nil;
  if (!ok) {
    _failed = YES;
    [self setSubtitle:[NSString stringWithFormat:@"Couldn't load stations: %@", NS(err)]];
    _retry.hidden = NO;
    if (visible) WDAnnounce(@"Couldn't load stations.");
    [self updateButtons];
    return;
  }
  size_t firstNew = append ? _stations.size() : 0;
  if (append) {
    std::set<std::string> have;
    for (auto& s : _stations) have.insert(s.key());
    for (auto& s : list)
      if (have.insert(s.key()).second) _stations.push_back(s);
  } else {
    _stations = list;
  }
  [_table reloadData];
  _mayHaveMore = more;
  _more.hidden = !_mayHaveMore;
  NSString* summary = [self summary];
  [self setSubtitle:summary];
  if (visible) {
    if (append) WDAnnounce([NSString stringWithFormat:@"%@ more.", countPhrase(_stations.size() - firstNew)]);
    else WDAnnounce(_stations.empty() ? @"No stations found." : [countPhrase(_stations.size()) stringByAppendingString:@"."]);
  }
  if (self.view.window.firstResponder == _table && _stations.size() > firstNew) {
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:firstNew] byExtendingSelection:NO];
    [_table scrollRowToVisible:(NSInteger)firstNew];
  }
  [self updateButtons];
}

- (NSString*)placeName {
  NSString* state = _state.enabled && _state.selectedItem.representedObject ? _state.selectedItem.title : nil;
  NSString* country = nil;
  if (_mode == WDListNear) country = _country.selectedItem.title;
  if (_mode == WDListCountries) {
    const wd::Facet* f = [self selectedFacet];
    if (f) country = NS(f->display.empty() ? f->name : f->display);
  }
  if (state && country) return [NSString stringWithFormat:@"%@, %@", state, country];
  return state ?: country ?: @"";
}

- (NSString*)summary {
  size_t n = _stations.size();
  NSString* more = _mayHaveMore ? @" Show More loads the next ones." : @"";
  switch (_mode) {
    case WDListFavorites:
      return n == 0 ? @"No favorites yet. Find a station you like, then choose Add to Favorites."
                    : [NSString stringWithFormat:@"%@. Your favorites, in your own order.", countPhrase(n)];
    case WDListRecent:
      return n == 0 ? @"Nothing played yet." : [NSString stringWithFormat:@"The last %@ you played, most recent first.", countPhrase(n)];
    case WDListSearch:
      return n == 0 ? @"No stations found. Try fewer words or fewer filters."
                    : [NSString stringWithFormat:@"%@ found.%@", countPhrase(n), more];
    case WDListPopular: return [NSString stringWithFormat:@"The most played stations worldwide: %@.%@", countPhrase(n), more];
    case WDListTrending: return [NSString stringWithFormat:@"Stations getting more listeners right now: %@.%@", countPhrase(n), more];
    case WDListNear:
      return n == 0 ? [NSString stringWithFormat:@"No stations found in %@.", [self placeName]]
                    : [NSString stringWithFormat:@"Stations in %@: %@.%@", [self placeName], countPhrase(n), more];
    case WDListHD: {
      NSString* where = _state.selectedItem.representedObject ? [NSString stringWithFormat:@" in %@", _state.selectedItem.title] : @"";
      return n == 0 ? [NSString stringWithFormat:@"No HD Radio channels found%@.", where]
                    : [NSString stringWithFormat:@"HD Radio channels streamed online%@, including HD2 and HD3 channels: %@.", where,
                                                 countPhrase(n)];
    }
    default: {
      const wd::Facet* f = [self selectedFacet];
      NSString* what = _mode == WDListCountries ? [self placeName] : f ? NS(f->display.empty() ? f->name : f->display) : @"";
      return n == 0 ? [NSString stringWithFormat:@"No stations found for %@.", what]
                    : [NSString stringWithFormat:@"%@: %@.%@", what, countPhrase(n), more];
    }
  }
}

- (void)reloadFromLibrary {
  std::string selKey;
  NSInteger oldRow = _table.selectedRow;
  if (oldRow >= 0 && oldRow < (NSInteger)_stations.size()) selKey = _stations[(size_t)oldRow].key();
  _stations.clear();
  _notes.clear();
  if (_mode == WDListFavorites) {
    for (auto& f : gCore->library().favorites) {
      _stations.push_back(f.station);
      _notes.push_back(f.note);
    }
  } else {
    _stations = gCore->library().recents;
  }
  [_table reloadData];
  NSInteger sel = -1;
  for (size_t i = 0; i < _stations.size() && !selKey.empty(); ++i)
    if (_stations[i].key() == selKey) sel = (NSInteger)i;
  if (sel < 0 && oldRow >= 0 && !_stations.empty()) sel = std::min<NSInteger>(oldRow, (NSInteger)_stations.size() - 1);
  if (sel >= 0) {
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)sel] byExtendingSelection:NO];
    [_table scrollRowToVisible:sel];
  }
  [self setSubtitle:[self summary]];
  [self updateButtons];
}

// ------------------------------------------------------------------------------------------------
#pragma mark Facets

- (void)loadFacetsIfNeeded {
  if (!_facets.empty() || _facetsLoading) return;
  _facetsLoading = YES;
  _retry.hidden = YES;
  [self setSubtitle:@"Loading…"];
  __weak WDStationListPage* ws = self;
  void (^done)(const std::vector<wd::Facet>&, NSString*) = ^(const std::vector<wd::Facet>& list, NSString* error) {
    WDStationListPage* s = ws;
    if (!s) return;
    s->_facetsLoading = NO;
    if (error) {
      [s setSubtitle:[NSString stringWithFormat:@"Couldn't load the list: %@", error]];
      s->_retry.hidden = NO;
      return;
    }
    s->_facets = list;
    [s applyFacetFilter];
    NSString* kind = s->_mode == WDListCountries ? @"country" : s->_mode == WDListLanguages ? @"language" : @"genre";
    if (s->_mode == WDListInternet)
      [s setSubtitle:@"Stations made only for the internet: laut.fm, SomaFM and the Icecast directory. Choose a genre, "
                     @"or All Internet Radio."];
    else
      [s setSubtitle:[NSString stringWithFormat:@"Choose a %@ to see its stations.", kind]];
    if (s->_mode == WDListCountries && s->_chosenFacet.empty()) [s selectFacetNamed:gCore->homeCountry()];
    if (s->_mode == WDListInternet && s->_chosenFacet.empty()) [s selectFacetNamed:"*"];
  };
  if (_mode == WDListInternet) {  // the app's own list: no network
    std::vector<wd::Facet> list;
    wd::Facet all;
    all.name = "*";
    all.display = "All Internet Radio";
    all.stationCount = (int)wd::catalogInternetCount();
    list.push_back(all);
    for (auto& f : wd::catalogInternetGenres()) list.push_back(f);
    done(list, nil);
    return;
  }
  if (_mode == WDListCountries) [[WDFacets shared] countries:done];
  else if (_mode == WDListGenres) [[WDFacets shared] genres:done];
  else [[WDFacets shared] languages:done];
}

- (std::string)facetValue:(const wd::Facet&)f {
  return _mode == WDListCountries ? f.code : f.name;
}

- (void)applyFacetFilter {
  std::string keep;
  const wd::Facet* cur = [self selectedFacet];
  if (cur) keep = [self facetValue:*cur];
  std::string filter = STD(_facetFilter.stringValue);
  _facetRows.clear();
  for (size_t i = 0; i < _facets.size(); ++i) {
    const wd::Facet& f = _facets[i];
    if ([self facetValue:f].empty()) continue;
    if (filter.empty() || wd::icontains(f.display, filter) || wd::icontains(f.name, filter)) _facetRows.push_back(i);
  }
  [_facetTable reloadData];
  if (!keep.empty()) [self selectFacetNamed:keep];
}

- (void)selectFacetNamed:(const std::string&)value {
  for (size_t r = 0; r < _facetRows.size(); ++r) {
    if ([self facetValue:_facets[_facetRows[r]]] == value) {
      [_facetTable selectRowIndexes:[NSIndexSet indexSetWithIndex:r] byExtendingSelection:NO];
      [_facetTable scrollRowToVisible:(NSInteger)r];
      return;
    }
  }
}

- (const wd::Facet*)selectedFacet {
  NSInteger r = _facetTable.selectedRow;
  if (r < 0 || r >= (NSInteger)_facetRows.size()) return nullptr;
  return &_facets[_facetRows[(size_t)r]];
}

- (void)facetFilterChanged:(id)sender {
  [self applyFacetFilter];
}

- (void)facetChosen {
  [self facetChosenNowAndFocusStations:NO];
}

- (void)facetChosenNowAndFocusStations:(BOOL)focus {
  [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(facetChosen) object:nil];
  const wd::Facet* f = [self selectedFacet];
  if (!f) return;
  std::string value = [self facetValue:*f];
  if (value != _chosenFacet || _failed || _stations.empty()) {
    _chosenFacet = value;
    if (_mode == WDListCountries) [self fillStatesFor:NS(value) select:nil then:nil];
    [self load:NO];
  }
  if (focus) [self.view.window makeFirstResponder:_table];
}

// ------------------------------------------------------------------------------------------------
#pragma mark Table data

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tv {
  return tv == _facetTable ? (NSInteger)_facetRows.size() : (NSInteger)_stations.size();
}

- (NSView*)tableView:(NSTableView*)tv viewForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
  NSString* ident = col.identifier;
  BOOL withLogo = tv == _table && [ident isEqualToString:@"name"];
  NSString* reuse = tv == _facetTable ? [@"f-" stringByAppendingString:ident] : ident;
  NSTableCellView* cell = [tv makeViewWithIdentifier:reuse owner:self];
  if (!cell) {
    cell = [[NSTableCellView alloc] initWithFrame:NSZeroRect];
    cell.identifier = reuse;
    NSTextField* t = WDLabel(@"", 13, NSFontWeightRegular);
    t.translatesAutoresizingMaskIntoConstraints = NO;
    [cell addSubview:t];
    cell.textField = t;
    if (withLogo) {
      NSImageView* img = [NSImageView new];
      img.translatesAutoresizingMaskIntoConstraints = NO;
      img.imageScaling = NSImageScaleProportionallyUpOrDown;
      img.wantsLayer = YES;
      img.layer.cornerRadius = 4;
      img.layer.masksToBounds = YES;
      img.accessibilityElement = NO;
      [cell addSubview:img];
      cell.imageView = img;
      [NSLayoutConstraint activateConstraints:@[
        [img.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2],
        [img.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        [img.widthAnchor constraintEqualToConstant:20],
        [img.heightAnchor constraintEqualToConstant:20],
        [t.leadingAnchor constraintEqualToAnchor:img.trailingAnchor constant:8],
      ]];
    } else {
      [t.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2].active = YES;
    }
    [t.trailingAnchor constraintLessThanOrEqualToAnchor:cell.trailingAnchor constant:-2].active = YES;
    [t.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor].active = YES;
  }
  if (tv == _facetTable) {
    const wd::Facet& f = _facets[_facetRows[(size_t)row]];
    if ([ident isEqualToString:@"count"]) {
      cell.textField.stringValue = [NSNumberFormatter localizedStringFromNumber:@(f.stationCount)
                                                                    numberStyle:NSNumberFormatterDecimalStyle];
      cell.textField.textColor = NSColor.secondaryLabelColor;
    } else {
      cell.textField.stringValue = NS(f.display.empty() ? f.name : f.display);
    }
    return cell;
  }
  const wd::Station& s = _stations[(size_t)row];
  NSString* text = @"";
  if ([ident isEqualToString:@"name"]) {
    text = NS(gCore->library().displayName(s));
    WDLoadFavicon(s.favicon, cell.imageView, WDSymbol(@"radio", 13));
  } else if ([ident isEqualToString:@"location"]) {
    text = NS(s.location());
  } else if ([ident isEqualToString:@"genre"]) {
    text = NS(s.genre(3));
  } else if ([ident isEqualToString:@"quality"]) {
    std::string q = s.quality();
    if (_mode == WDListHD && s.isHdRadio()) q = s.hdChannel() + (q.empty() ? "" : " \xC2\xB7 " + q);
    text = NS(q);
  } else if ([ident isEqualToString:@"note"]) {
    text = (size_t)row < _notes.size() ? NS(_notes[(size_t)row]) : @"";
  }
  cell.textField.stringValue = text;
  cell.textField.textColor = [ident isEqualToString:@"name"] ? NSColor.labelColor : NSColor.secondaryLabelColor;
  return cell;
}

- (NSString*)tableView:(NSTableView*)tv typeSelectStringForTableColumn:(NSTableColumn*)col row:(NSInteger)row {
  if (tv == _facetTable) {
    if (![col.identifier isEqualToString:@"facet"]) return nil;
    const wd::Facet& f = _facets[_facetRows[(size_t)row]];
    return NS(f.display.empty() ? f.name : f.display);
  }
  if (![col.identifier isEqualToString:@"name"]) return nil;
  return NS(gCore->library().displayName(_stations[(size_t)row]));
}

- (void)tableViewSelectionDidChange:(NSNotification*)n {
  if (n.object == _facetTable) {
    // wait until the selection settles, so arrowing through the list doesn't start a search per row
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(facetChosen) object:nil];
    [self performSelector:@selector(facetChosen) withObject:nil afterDelay:0.35];
    return;
  }
  [self updateButtons];
}

// ------------------------------------------------------------------------------------------------
#pragma mark Context menu

- (void)menuNeedsUpdate:(NSMenu*)menu {
  [menu removeAllItems];
  NSInteger row = _table.clickedRow >= 0 ? _table.clickedRow : _table.selectedRow;
  if (row < 0 || row >= (NSInteger)_stations.size()) return;
  if (_table.selectedRow != row) [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)row] byExtendingSelection:NO];
  const wd::Station& s = _stations[(size_t)row];
  BOOL fav = gCore->library().isFavorite(s);
  auto add = ^(NSString* title, SEL action, BOOL enabled) {
    NSMenuItem* it = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:@""];
    it.target = self;
    it.enabled = enabled;
    [menu addItem:it];
  };
  menu.autoenablesItems = NO;
  add(@"Play", @selector(playSelected:), YES);
  add(fav ? @"Remove from Favorites" : @"Add to Favorites", @selector(toggleFavSelected:), YES);
  add(@"Details…", @selector(detailsSelected:), YES);
  add(@"Copy Stream Address", @selector(copySelected:), YES);
  add(@"Open Station Website", @selector(websiteSelected:), !s.homepage.empty());
  if (_mode == WDListFavorites) {
    [menu addItem:NSMenuItem.separatorItem];
    add(@"Rename…", @selector(renameSelected:), YES);
    add(@"Move Up", @selector(moveUp:), row > 0);
    add(@"Move Down", @selector(moveDown:), row + 1 < (NSInteger)_stations.size());
  }
}

// ------------------------------------------------------------------------------------------------
#pragma mark Actions

- (BOOL)selectedRow:(NSInteger*)out {
  NSInteger r = _table.selectedRow;
  if (r < 0 || r >= (NSInteger)_stations.size()) return NO;
  *out = r;
  return YES;
}

- (void)updateButtons {
  NSInteger r = -1;
  BOOL has = [self selectedRow:&r];
  _play.enabled = has;
  _details.enabled = has;
  _fav.enabled = has;
  BOOL fav = has && gCore->library().isFavorite(_stations[(size_t)r]);
  NSString* t = fav ? @"Remove from Favorites" : @"Add to Favorites";
  if (![_fav.title isEqualToString:t]) {
    _fav.title = t;
    _fav.accessibilityLabel = t;
    _fav.image = WDSymbol(fav ? @"heart.fill" : @"heart", 14);
  }
  if (_mode == WDListFavorites) {
    _up.enabled = has && r > 0;
    _down.enabled = has && r + 1 < (NSInteger)_stations.size();
    _rename.enabled = has;
    _remove.enabled = has;
  }
  if (_clear) _clear.enabled = !_stations.empty();
}

- (void)rowDoubleClicked:(id)sender {
  NSInteger r = _table.clickedRow;
  if (r >= 0 && r < (NSInteger)_stations.size()) gCore->play(_stations[(size_t)r]);
}

- (void)playSelected:(id)sender {
  NSInteger r;
  if ([self selectedRow:&r]) gCore->play(_stations[(size_t)r]);
}

- (void)toggleFavSelected:(id)sender {
  NSInteger r;
  if (![self selectedRow:&r]) return;
  wd::Station s = _stations[(size_t)r];
  if (gCore->library().isFavorite(s)) gCore->removeFavorite(s);
  else gCore->addFavorite(s);
  [self updateButtons];
}

- (void)detailsSelected:(id)sender {
  NSInteger r;
  if ([self selectedRow:&r]) [gApp showDetailsFor:_stations[(size_t)r]];
}

- (void)copySelected:(id)sender {
  NSInteger r;
  if (![self selectedRow:&r]) return;
  [NSPasteboard.generalPasteboard clearContents];
  [NSPasteboard.generalPasteboard setString:NS(_stations[(size_t)r].playUrl()) forType:NSPasteboardTypeString];
  WDAnnounce(@"Stream address copied.");
}

- (void)websiteSelected:(id)sender {
  NSInteger r;
  if (![self selectedRow:&r]) return;
  NSURL* u = [NSURL URLWithString:NS(_stations[(size_t)r].homepage)];
  if (u && ([u.scheme isEqualToString:@"http"] || [u.scheme isEqualToString:@"https"])) [[NSWorkspace sharedWorkspace] openURL:u];
}

- (void)moveBy:(int)delta {
  NSInteger r;
  if (![self selectedRow:&r]) return;
  NSInteger to = r + delta;
  if (to < 0 || to >= (NSInteger)_stations.size()) return;
  gCore->library().moveFavorite((int)r, delta);
  gCore->library().save();
  [self reloadFromLibrary];
  WDAnnounce([NSString stringWithFormat:@"Moved to position %ld of %lu.", (long)to + 1, (unsigned long)_stations.size()]);
}

- (void)moveUp:(id)sender {
  [self moveBy:-1];
}
- (void)moveDown:(id)sender {
  [self moveBy:+1];
}

- (void)renameSelected:(id)sender {
  NSInteger r;
  if ([self selectedRow:&r]) [gApp renameFavoriteAtIndex:r];
}

- (void)removeSelected:(id)sender {
  NSInteger r;
  if (![self selectedRow:&r]) return;
  wd::Station s = _stations[(size_t)r];
  gCore->removeFavorite(s);
  [self reloadFromLibrary];
}

- (void)clearHistory:(id)sender {
  NSAlert* a = [NSAlert new];
  a.messageText = @"Clear Recently Played?";
  a.informativeText = @"This empties the list of stations you played. Your favorites stay as they are.";
  [a addButtonWithTitle:@"Clear History"];
  [a addButtonWithTitle:@"Cancel"];
  if ([a runModal] != NSAlertFirstButtonReturn) return;
  gCore->library().recents.clear();
  gCore->library().touch();
  gCore->library().save();
  [self reloadFromLibrary];
  WDAnnounce(@"History cleared.");
}

- (void)showMore:(id)sender {
  [self load:YES];
}

- (void)retry:(id)sender {
  if ([self isFacetMode] && _facets.empty()) {
    [self loadFacetsIfNeeded];
  } else if (_mode == WDListNear && !_filtersFilled) {
    [self fillFiltersIfNeeded];
  } else {
    [self load:NO];
  }
}

- (void)search:(id)sender {
  [self load:NO];
}

- (void)countryChanged:(id)sender {
  NSString* cc = _country.selectedItem.representedObject ?: @"";
  __weak WDStationListPage* ws = self;
  if (_mode == WDListNear) {
    // Near Me is where you are: remember it (Settings shows the same place)
    gCore->library().settings.homeCountry = STD(cc);
    gCore->library().settings.homeState.clear();
    gCore->applySettings();
  }
  [self fillStatesFor:cc
               select:nil
                 then:^{
                   if (ws) [ws load:NO];
                 }];
}

- (void)filterChanged:(id)sender {
  if (_mode == WDListNear && sender == _state) {
    gCore->library().settings.homeState = STD(_state.selectedItem.representedObject);
    gCore->applySettings();
  }
  [self load:NO];
}

@end
