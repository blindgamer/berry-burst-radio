// Berry Burst Radio for Windows — the Type of radio, Brand and Model lists, shared by Now Playing and the Radio
// Sound page. Standard list views, as the first release's radio lists were: every Windows screen reader reads each
// row as you arrow through it, and the sound changes the moment a row is chosen. Keep them lists (see ui.h).
#include "ui.h"

#include <algorithm>

namespace wdw {
namespace {

int profileIndex(const std::string& id) {
  const auto& profs = wd::radioProfiles();
  for (size_t i = 0; i < profs.size(); ++i)
    if (profs[i].id == id) return (int)i;
  return -1;
}

int categoryIndex(const std::string& id) {
  const auto& cats = wd::profileCategories();
  for (size_t i = 0; i < cats.size(); ++i)
    if (cats[i].id == id) return (int)i;
  return -1;
}

// Replaces every row of a one-column list (the first release filled its Radio list the same way).
void fillList(HWND list, const std::vector<std::wstring>& rows) {
  SendMessageW(list, WM_SETREDRAW, FALSE, 0);
  ListView_DeleteAllItems(list);
  for (size_t i = 0; i < rows.size(); ++i) setListRow(list, (int)i, {rows[i]}, true);
  SendMessageW(list, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(list, nullptr, TRUE);
}

}  // namespace

std::string radioAnnouncement(const std::string& profileId) {
  const wd::RadioProfileInfo* p = wd::findProfile(profileId);
  if (!p || p->id == wd::kOriginalProfileId) return "Original Sound, no radio.";
  return "Radio: " + wd::radioTitle(*p) + ".";
}

void RadioChooser::attach(HWND page, HWND type, HWND brand, HWND model, UINT_PTR announceTimer) {
  page_ = page;
  type_ = type;
  brand_ = brand;
  model_ = model;
  timer_ = announceTimer;
  types_.clear();
  std::vector<std::wstring> rows;
  for (auto& t : wd::radioTypes()) {
    int c = categoryIndex(t);
    if (c < 0) continue;
    types_.push_back(c);
    rows.push_back(u16(wd::profileCategories()[(size_t)c].name));
  }
  syncing_ = true;
  fillList(type_, rows);
  syncing_ = false;
  sync();
}

void RadioChooser::fillBrands(const std::string& type) {
  brandsType_ = type;
  brands_ = wd::brandsOfType(type);
  std::vector<std::wstring> rows;
  for (auto& b : brands_) rows.push_back(u16(b));
  fillList(brand_, rows);
}

void RadioChooser::fillModels(const std::string& type, const std::string& brand) {
  modelsKey_ = type + "\x1F" + brand;
  models_ = wd::modelsOf(type, brand);
  std::vector<std::wstring> rows;
  for (size_t i : models_) rows.push_back(u16(wd::modelLabel(wd::radioProfiles()[i])));
  fillList(model_, rows);
}

// Shows a row as chosen (selected, with the keyboard focus on it, in view) without acting on it. The list the
// user is arrowing through already shows it: leave that one alone. No row (-1): the first row gets the focus
// without being chosen, so Tab into the list still lands on a row.
void RadioChooser::selectRow(HWND list, int row) {
  if (row < 0) {
    if (listSelection(list) < 0 && ListView_GetItemCount(list) > 0) ListView_SetItemState(list, 0, LVIS_FOCUSED, LVIS_FOCUSED);
    return;
  }
  bool focused = (ListView_GetItemState(list, row, LVIS_FOCUSED) & LVIS_FOCUSED) != 0;
  if (listSelection(list) == row && (focused || GetFocus() == list)) return;
  listSelect(list, row, true);
}

void RadioChooser::sync() {
  if (!type_) return;
  const auto& set = app_.core.library().settings;
  const wd::RadioProfileInfo* p = wd::findProfile(set.profileId);
  if (!p) p = wd::findProfile(wd::kOriginalProfileId);
  if (!p) return;
  std::string type = p->categoryId, brand = wd::brandLabel(*p);
  syncing_ = true;
  auto t = std::find(types_.begin(), types_.end(), categoryIndex(type));
  selectRow(type_, t != types_.end() ? (int)(t - types_.begin()) : -1);
  if (type != brandsType_) fillBrands(type);
  auto b = std::find(brands_.begin(), brands_.end(), brand);
  selectRow(brand_, b != brands_.end() ? (int)(b - brands_.begin()) : -1);
  if (type + "\x1F" + brand != modelsKey_) fillModels(type, brand);
  int pi = profileIndex(p->id);
  auto m = std::find(models_.begin(), models_.end(), (size_t)pi);
  selectRow(model_, pi >= 0 && m != models_.end() ? (int)(m - models_.begin()) : -1);
  syncing_ = false;
}

void RadioChooser::sizeColumns() {
  for (HWND list : {type_, brand_, model_}) {
    if (!list) continue;
    RECT r;
    GetWindowRect(list, &r);
    int w = (int)(r.right - r.left) - GetSystemMetrics(SM_CXVSCROLL) - app_.S(4);
    setListColumns(list, {std::max(app_.S(60), w)});
  }
}

bool RadioChooser::onNotify(NMHDR* nm) {
  if (!nm || !owns(nm->hwndFrom) || nm->code != LVN_ITEMCHANGED || syncing_) return false;
  auto* lv = reinterpret_cast<NMLISTVIEW*>(nm);
  bool nowSelected = (lv->uChanged & LVIF_STATE) && (lv->uNewState & LVIS_SELECTED) && !(lv->uOldState & LVIS_SELECTED);
  if (!nowSelected || lv->iItem < 0) return false;
  wd::AppCore& core = app_.core;
  const auto& set = core.library().settings;
  std::string before = set.profileId;
  bool wasOriginal = set.bypass;
  size_t row = (size_t)lv->iItem;
  if (nm->hwndFrom == model_) {
    if (row >= models_.size()) return false;
    const wd::RadioProfileInfo& prof = wd::radioProfiles()[models_[row]];
    core.selectProfile(prof.id);
    // the screen reader reads the model itself
    if (wasOriginal && prof.id != wd::kOriginalProfileId) app_.announce("Original Sound is off.");
  } else {
    std::string pid;
    if (nm->hwndFrom == type_) {
      if (row >= types_.size()) return false;
      pid = core.selectCategory(wd::profileCategories()[(size_t)types_[row]].id);
    } else {
      if (row >= brands_.size()) return false;
      pid = core.selectBrand(brandsType_, brands_[row]);
    }
    // Once arrowing pauses (the screen reader has read the new type or brand), say which radio plays now.
    if (!pid.empty() && (pid != before || wasOriginal)) SetTimer(page_, timer_, 700, nullptr);
  }
  sync();
  return true;
}

bool RadioChooser::onTimer(UINT_PTR id) {
  if (!timer_ || id != timer_) return false;
  KillTimer(page_, timer_);
  app_.announce(radioAnnouncement(app_.core.library().settings.profileId));
  return true;
}

}  // namespace wdw
