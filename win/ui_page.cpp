// Berry Burst Radio for Windows — the page base class and small helpers shared by all pages.
#include "ui.h"

#include <algorithm>

namespace wdw {

// ---------------------------------------------------------------------------------------------
// Page

HWND Page::create(HWND parent) {
  hwnd_ = CreateWindowExW(WS_EX_CONTROLPARENT, L"WorldDialPanel", L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 100, 100,
                          parent, nullptr, app_.inst, this);
  if (!hwnd_) {
    wd::logf("Windows: creating the %s page failed: %s", id_.c_str(), winErrText(GetLastError()).c_str());
    return nullptr;
  }
  build();
  return hwnd_;
}

COLORREF Page::background() const { return app_.theme.window; }

bool Page::onCard(HWND ctl) const { return std::find(card_.begin(), card_.end(), ctl) != card_.end(); }

bool Page::isSecondary(HWND ctl) const {
  return std::find(secondary_.begin(), secondary_.end(), ctl) != secondary_.end();
}

int Page::S(int v) const { return app_.S(v); }

void Page::place(HWND h, int x, int y, int w, int hgt) {
  if (!h) return;
  SetWindowPos(h, nullptr, x, y, std::max(0, w), std::max(0, hgt), SWP_NOZORDER | SWP_NOACTIVATE);
}

void Page::show(HWND h, bool on) {
  if (!h) return;
  bool visible = (GetWindowLongW(h, GWL_STYLE) & WS_VISIBLE) != 0;
  if (visible == on) return;
  if (!on) {
    HWND f = GetFocus();
    if (f && (f == h || IsChild(h, f))) {
      HWND next = GetNextDlgTabItem(hwnd_, h, FALSE);
      if (!next || next == h) next = GetNextDlgTabItem(app_.main, h, FALSE);
      ShowWindow(h, SW_HIDE);
      if (next && next != h) SetFocus(next);
      return;
    }
  }
  ShowWindow(h, on ? SW_SHOWNA : SW_HIDE);
}

HWND Page::addStatic(const std::wstring& text, int fontRole, DWORD extra) {
  HWND h = CreateWindowExW(0, WC_STATICW, text.c_str(), WS_CHILD | WS_VISIBLE | SS_NOPREFIX | extra, 0, 0, 10, 10,
                           hwnd_, (HMENU)(INT_PTR)nextId_++, app_.inst, nullptr);
  app_.setFontRole(h, fontRole);
  return h;
}

HWND Page::addButton(const std::wstring& text, bool primary) {
  HWND h = CreateWindowExW(0, WC_BUTTONW, text.c_str(),
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | (primary ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), 0, 0,
                           10, 10, hwnd_, (HMENU)(INT_PTR)nextId_++, app_.inst, nullptr);
  app_.setFontRole(h, FR_BODY);
  return h;
}

HWND Page::addCheck(const std::wstring& text) {
  HWND h = CreateWindowExW(0, WC_BUTTONW, text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 10,
                           10, hwnd_, (HMENU)(INT_PTR)nextId_++, app_.inst, nullptr);
  app_.setFontRole(h, FR_BODY);
  return h;
}

HWND Page::addEdit(const std::wstring& accName, const std::wstring& cue) {
  HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0,
                           10, 10, hwnd_, (HMENU)(INT_PTR)nextId_++, app_.inst, nullptr);
  app_.setFontRole(h, FR_BODY);
  app_.setAccName(h, accName);
  SendMessageW(h, EM_LIMITTEXT, 200, 0);
  if (!cue.empty()) SendMessageW(h, EM_SETCUEBANNER, FALSE, (LPARAM)cue.c_str());
  return h;
}

HWND Page::addCombo(const std::wstring& accName) {
  DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST;
  HWND h = CreateWindowExW(0, WC_COMBOBOXW, L"", style, 0, 0, 10, S(300), hwnd_, (HMENU)(INT_PTR)nextId_++, app_.inst,
                           nullptr);
  app_.setFontRole(h, FR_BODY);
  app_.setAccName(h, accName);
  SendMessageW(h, CB_SETMINVISIBLE, 14, 0);
  return h;
}

HWND Page::addTrackbar(const std::wstring& accName, int lo, int hi) {
  // TBS_DOWNISLEFT: Up arrow and Page Up raise the value, as screen-reader users expect.
  HWND h = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS | TBS_DOWNISLEFT,
                           0, 0, 10, 10, hwnd_, (HMENU)(INT_PTR)nextId_++, app_.inst, nullptr);
  SendMessageW(h, TBM_SETRANGEMIN, FALSE, lo);
  SendMessageW(h, TBM_SETRANGEMAX, TRUE, hi);
  SendMessageW(h, TBM_SETLINESIZE, 0, 5);
  SendMessageW(h, TBM_SETPAGESIZE, 0, 10);
  app_.setAccName(h, accName);
  return h;
}

HWND Page::addList(const std::wstring& accName, const std::vector<std::wstring>& columns, bool headers) {
  DWORD style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS;
  if (!headers) style |= LVS_NOCOLUMNHEADER;
  HWND h = CreateWindowExW(0, WC_LISTVIEWW, L"", style, 0, 0, 10, 10, hwnd_, (HMENU)(INT_PTR)nextId_++, app_.inst,
                           nullptr);
  ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
  app_.setFontRole(h, FR_BODY);
  for (size_t i = 0; i < columns.size(); ++i) {
    LVCOLUMNW c{};
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    c.pszText = const_cast<wchar_t*>(columns[i].c_str());
    c.cx = S(120);
    c.iSubItem = (int)i;
    ListView_InsertColumn(h, (int)i, &c);
  }
  app_.setAccName(h, accName);
  setRowHeight(h);
  return h;
}

// Taller rows read better: a 1-pixel-wide image list sets the row height.
void Page::setRowHeight(HWND list) {
  HIMAGELIST il = ImageList_Create(1, S(26), ILC_COLOR32, 1, 0);
  HIMAGELIST old = ListView_SetImageList(list, il, LVSIL_SMALL);
  if (old) ImageList_Destroy(old);
}

int Page::flowButtons(const std::vector<HWND>& buttons, int x, int y, int right) {
  int bx = x, by = y, h = S(32), gap = S(8);
  bool any = false;
  for (HWND b : buttons) {
    if (!b || !(GetWindowLongW(b, GWL_STYLE) & WS_VISIBLE)) continue;
    int w = buttonWidth(b, S(88));
    if (any && bx + w > right) {
      bx = x;
      by += h + gap;
    }
    place(b, bx, by, w, h);
    bx += w + gap;
    any = true;
  }
  return any ? by + h : y;
}

// ---------------------------------------------------------------------------------------------
// helpers

std::wstring windowText(HWND h) {
  if (!h) return std::wstring();
  int n = GetWindowTextLengthW(h);
  if (n <= 0) return std::wstring();
  std::wstring s((size_t)n + 1, L'\0');
  int got = GetWindowTextW(h, &s[0], n + 1);
  s.resize((size_t)std::max(0, got));
  return s;
}

bool setTextIfChanged(HWND h, const std::wstring& text) {
  if (!h || windowText(h) == text) return false;
  SetWindowTextW(h, text.c_str());
  return true;
}

std::wstring escapeAmp(const std::wstring& s) {
  std::wstring o;
  o.reserve(s.size());
  for (wchar_t c : s) {
    if (c == L'&') o += L'&';
    o += c;
  }
  return o;
}

std::wstring withCrLf(const std::string& utf8) {
  std::wstring w = u16(utf8), o;
  o.reserve(w.size() + w.size() / 16);
  for (size_t i = 0; i < w.size(); ++i) {
    if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r')) o += L'\r';
    o += w[i];
  }
  return o;
}

int measureTextHeight(HWND ctl, int width) {
  std::wstring t = windowText(ctl);
  HDC dc = GetDC(ctl);
  HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageW(ctl, WM_GETFONT, 0, 0));
  TEXTMETRICW tm{};
  GetTextMetricsW(dc, &tm);
  int h = tm.tmHeight;
  if (!t.empty()) {
    RECT r = {0, 0, std::max(1, width), 0};
    DrawTextW(dc, t.c_str(), (int)t.size(), &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
    h = std::max(h, (int)(r.bottom - r.top));
  }
  SelectObject(dc, old);
  ReleaseDC(ctl, dc);
  return h;
}

int measureTextWidth(HWND ctl) {
  std::wstring t = windowText(ctl);
  HDC dc = GetDC(ctl);
  HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageW(ctl, WM_GETFONT, 0, 0));
  SIZE sz{0, 0};
  if (!t.empty()) {
    RECT r = {0, 0, 0, 0};
    DrawTextW(dc, t.c_str(), (int)t.size(), &r, DT_CALCRECT | DT_SINGLELINE);
    sz.cx = r.right - r.left;
  }
  SelectObject(dc, old);
  ReleaseDC(ctl, dc);
  return sz.cx;
}

int buttonWidth(HWND btn, int minWidth) {
  int w = measureTextWidth(btn) + (g_app ? g_app->S(32) : 32);
  return std::max(minWidth, w);
}

void fillCombo(HWND combo, const std::vector<std::wstring>& items, int sel) {
  SendMessageW(combo, WM_SETREDRAW, FALSE, 0);
  SendMessageW(combo, CB_RESETCONTENT, 0, 0);
  for (auto& s : items) SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)s.c_str());
  if (sel >= 0 && sel < (int)items.size()) SendMessageW(combo, CB_SETCURSEL, (WPARAM)sel, 0);
  SendMessageW(combo, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(combo, nullptr, TRUE);
}

int comboIndex(HWND combo) { return (int)SendMessageW(combo, CB_GETCURSEL, 0, 0); }

int listSelection(HWND list) { return ListView_GetNextItem(list, -1, LVNI_SELECTED); }

void listSelect(HWND list, int row, bool ensureVisible) {
  int n = ListView_GetItemCount(list);
  if (n <= 0) return;
  row = std::max(0, std::min(row, n - 1));
  ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
  ListView_SetItemState(list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
  ListView_SetSelectionMark(list, row);
  if (ensureVisible) ListView_EnsureVisible(list, row, FALSE);
}

void setListColumns(HWND list, const std::vector<int>& widths) {
  for (size_t i = 0; i < widths.size(); ++i) ListView_SetColumnWidth(list, (int)i, widths[i]);
}

void setListRow(HWND list, int row, const std::vector<std::wstring>& cells, bool insert) {
  if (cells.empty()) return;
  LVITEMW it{};
  it.mask = LVIF_TEXT;
  it.iItem = row;
  it.iSubItem = 0;
  it.pszText = const_cast<wchar_t*>(cells[0].c_str());
  if (insert) {
    if (ListView_InsertItem(list, &it) < 0) return;
  } else {
    ListView_SetItem(list, &it);
  }
  for (size_t c = 1; c < cells.size(); ++c) ListView_SetItemText(list, row, (int)c, const_cast<wchar_t*>(cells[c].c_str()));
}

std::vector<std::wstring> stationCells(App& app, const wd::Station& s, const std::string* note) {
  std::vector<std::wstring> c;
  c.push_back(u16(app.core.library().displayName(s)));
  c.push_back(u16(s.location()));
  c.push_back(u16(s.genre()));
  if (note) {
    c.push_back(u16(*note));
  } else {
    std::string q = s.quality();
    std::string hd = s.hdChannel();
    if (!hd.empty() && q.find(hd) == std::string::npos) q = q.empty() ? hd : hd + ", " + q;
    c.push_back(u16(q));
  }
  return c;
}

std::wstring facetText(const wd::Facet& f) {
  std::string n = f.display.empty() ? f.name : f.display;
  return u16(n);
}

void drawCard(HDC dc, const RECT& r) {
  if (!g_app) return;
  const Theme& t = g_app->theme;
  HPEN pen = CreatePen(PS_SOLID, 1, t.border);
  HGDIOBJ op = SelectObject(dc, pen);
  HGDIOBJ ob = SelectObject(dc, t.highContrast ? GetStockObject(NULL_BRUSH) : (HGDIOBJ)t.brCard);
  int rad = g_app->S(14);
  RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
  SelectObject(dc, ob);
  SelectObject(dc, op);
  DeleteObject(pen);
}

void drawFrame(HDC dc, const RECT& r) {
  if (!g_app) return;
  HBRUSH b = CreateSolidBrush(g_app->theme.border);
  RECT f = r;
  InflateRect(&f, 1, 1);
  FrameRect(dc, &f, b);
  DeleteObject(b);
}

// A simple radio, drawn with shapes, for stations without a logo.
static void drawRadioGlyph(HDC dc, const RECT& box) {
  const Theme& t = g_app->theme;
  int w = box.right - box.left, h = box.bottom - box.top;
  int s = std::min(w, h);
  int x0 = box.left + (w - s) / 2, y0 = box.top + (h - s) / 2;
  COLORREF body = t.highContrast ? t.text : t.accent;
  COLORREF face = t.highContrast ? t.window : (t.dark ? RGB(0x25, 0x27, 0x2C) : RGB(0xFF, 0xFF, 0xFF));
  // rounded tile behind the radio
  HBRUSH tile = CreateSolidBrush(t.highContrast ? t.window : (t.dark ? RGB(0x2F, 0x32, 0x39) : RGB(0xE8, 0xEE, 0xFB)));
  HPEN none = (HPEN)GetStockObject(NULL_PEN);
  HGDIOBJ op = SelectObject(dc, none);
  HGDIOBJ ob = SelectObject(dc, tile);
  RoundRect(dc, x0, y0, x0 + s, y0 + s, s / 4, s / 4);
  // antenna
  HPEN ant = CreatePen(PS_SOLID, std::max(2, s / 40), body);
  SelectObject(dc, ant);
  MoveToEx(dc, x0 + s * 30 / 100, y0 + s * 36 / 100, nullptr);
  LineTo(dc, x0 + s * 70 / 100, y0 + s * 16 / 100);
  // body
  HBRUSH bb = CreateSolidBrush(body);
  SelectObject(dc, none);
  SelectObject(dc, bb);
  RoundRect(dc, x0 + s * 16 / 100, y0 + s * 36 / 100, x0 + s * 84 / 100, y0 + s * 80 / 100, s / 8, s / 8);
  // speaker and dial
  HBRUSH fb = CreateSolidBrush(face);
  SelectObject(dc, fb);
  Ellipse(dc, x0 + s * 24 / 100, y0 + s * 44 / 100, x0 + s * 50 / 100, y0 + s * 72 / 100);
  RoundRect(dc, x0 + s * 56 / 100, y0 + s * 46 / 100, x0 + s * 77 / 100, y0 + s * 56 / 100, s / 30, s / 30);
  Ellipse(dc, x0 + s * 61 / 100, y0 + s * 60 / 100, x0 + s * 71 / 100, y0 + s * 70 / 100);
  SelectObject(dc, ob);
  SelectObject(dc, op);
  DeleteObject(tile);
  DeleteObject(ant);
  DeleteObject(bb);
  DeleteObject(fb);
}

void drawLogo(HDC dc, const RECT& box) {
  if (!g_app) return;
  App& a = *g_app;
  if (a.logo) {
    HDC mem = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(mem, a.logo);
    int w = box.right - box.left, h = box.bottom - box.top;
    int x = box.left + (w - a.logoW) / 2, y = box.top + (h - a.logoH) / 2;
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    AlphaBlend(dc, x, y, a.logoW, a.logoH, mem, 0, 0, a.logoW, a.logoH, bf);
    SelectObject(mem, old);
    DeleteDC(mem);
    return;
  }
  drawRadioGlyph(dc, box);
}

}  // namespace wdw
