// Berry Burst Radio for Windows — dialogs: Station Details, Rename Favorite and Help. They are real
// dialog boxes (built in memory), so Tab, Enter, Escape and screen readers work as everywhere in Windows.
#include "ui.h"

#include <dwmapi.h>
#include <uxtheme.h>

#include <functional>

namespace wdw {
namespace {

enum : WORD { kButton = 0x0080, kEdit = 0x0081, kStatic = 0x0082 };

// Builds a DLGTEMPLATE in memory (sizes in dialog units; the font is Segoe UI 9).
class DlgBuilder {
 public:
  DlgBuilder(const std::wstring& title, int cx, int cy) {
    add32(DS_SETFONT | DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU);
    add32(0);
    countAt_ = buf_.size();
    add16(0);  // number of items, filled in by item()
    add16(0);
    add16(0);
    add16((WORD)cx);
    add16((WORD)cy);
    add16(0);  // no menu
    add16(0);  // standard dialog class
    addStr(title);
    add16(9);
    addStr(L"Segoe UI");
  }
  void item(WORD cls, const std::wstring& text, WORD id, int x, int y, int cx, int cy, DWORD style) {
    if (buf_.size() % 2) add16(0);  // DWORD alignment
    add32(style | WS_CHILD | WS_VISIBLE);
    add32(0);
    add16((WORD)x);
    add16((WORD)y);
    add16((WORD)cx);
    add16((WORD)cy);
    add16(id);
    add16(0xFFFF);
    add16(cls);
    addStr(text);
    add16(0);  // no creation data
    buf_[countAt_]++;
  }
  const DLGTEMPLATE* get() const { return reinterpret_cast<const DLGTEMPLATE*>(buf_.data()); }

 private:
  void add16(WORD w) { buf_.push_back(w); }
  void add32(DWORD d) {
    add16(LOWORD(d));
    add16(HIWORD(d));
  }
  void addStr(const std::wstring& s) {
    for (wchar_t c : s) add16((WORD)c);
    add16(0);
  }
  std::vector<WORD> buf_;
  size_t countAt_ = 0;
};

using DlgFn = std::function<INT_PTR(HWND, UINT, WPARAM, LPARAM)>;

// Theme colours for a dialog and its controls (dark title bar, dark buttons and fields).
INT_PTR themeMessage(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (!g_app) return 0;
  const Theme& t = g_app->theme;
  if (t.highContrast) return 0;
  switch (m) {
    case WM_CTLCOLORDLG: return (INT_PTR)t.brWindow;
    case WM_CTLCOLORSTATIC: {
      HDC dc = (HDC)w;
      wchar_t cls[16] = {0};
      GetClassNameW((HWND)l, cls, 16);
      bool edit = lstrcmpiW(cls, L"Edit") == 0;  // read-only edits ask with WM_CTLCOLORSTATIC
      SetTextColor(dc, t.text);
      SetBkColor(dc, edit ? t.card : t.window);
      return (INT_PTR)(edit ? t.brCard : t.brWindow);
    }
    case WM_CTLCOLOREDIT:
      if (!t.dark) return 0;
      SetTextColor((HDC)w, t.text);
      SetBkColor((HDC)w, t.input);
      return (INT_PTR)t.brInput;
    case WM_CTLCOLORBTN:
      SetBkColor((HDC)w, t.window);
      return (INT_PTR)t.brWindow;
  }
  return 0;
}

void themeDialog(HWND dlg) {
  if (!g_app) return;
  const Theme& t = g_app->theme;
  BOOL dark = t.dark ? TRUE : FALSE;
  if (FAILED(DwmSetWindowAttribute(dlg, 20, &dark, sizeof dark))) DwmSetWindowAttribute(dlg, 19, &dark, sizeof dark);
  if (!t.dark) return;
  EnumChildWindows(
      dlg,
      [](HWND c, LPARAM) -> BOOL {
        wchar_t cls[16] = {0};
        GetClassNameW(c, cls, 16);
        if (lstrcmpiW(cls, L"Button") == 0) SetWindowTheme(c, L"DarkMode_Explorer", nullptr);
        else if (lstrcmpiW(cls, L"Edit") == 0) SetWindowTheme(c, L"DarkMode_Explorer", nullptr);
        return TRUE;
      },
      0);
}

INT_PTR CALLBACK dialogProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_INITDIALOG) {
    SetWindowLongPtrW(h, DWLP_USER, l);
    themeDialog(h);
  }
  auto* fn = reinterpret_cast<DlgFn*>(GetWindowLongPtrW(h, DWLP_USER));
  if (!fn) return FALSE;
  INT_PTR r = themeMessage(h, m, w, l);
  if (r) return r;
  return (*fn)(h, m, w, l);
}

INT_PTR runDialog(HWND owner, const DlgBuilder& b, DlgFn fn) {
  INT_PTR r = DialogBoxIndirectParamW(g_app ? g_app->inst : GetModuleHandleW(nullptr), b.get(), owner, dialogProc,
                                      reinterpret_cast<LPARAM>(&fn));
  if (r == -1) wd::logf("Windows: a dialog could not be opened: %s", winErrText(GetLastError()).c_str());
  return r;
}

// Puts focus in a read-only text field without selecting all of it (screen readers then read it
// line by line instead of announcing one huge selection).
void focusText(HWND dlg, int id) {
  HWND e = GetDlgItem(dlg, id);
  SetFocus(e);
  SendMessageW(e, EM_SETSEL, 0, 0);
}

std::string detailsText(App& app, const wd::Station& s) {
  wd::Library& lib = app.core.library();
  std::string t;
  auto line = [&](const std::string& label, const std::string& value) {
    if (!wd::trim(value).empty()) t += label + ": " + value + "\n";
  };
  line("Name", s.name);
  int fav = lib.findFavorite(s);
  if (fav >= 0 && !lib.favorites[(size_t)fav].customName.empty()) line("Your name for it", lib.favorites[(size_t)fav].customName);
  line("Location", s.location());
  line("Language", wd::titleCase(s.language));
  line("Genre", s.genre(8));
  line("Quality", s.quality());
  line("HD Radio channel", s.hdChannel());
  line("Website", s.homepage);
  line("Stream address", s.playUrl());
  if (!s.url.empty() && s.url != s.playUrl()) line("Listed address", s.url);
  if (!s.uuid.empty()) {
    t += wd::format("Votes: %d. Plays counted by the directory: %d.\n", s.votes, s.clickCount);
    t += std::string("Directory check: ") + (s.lastCheckOk ? "the stream worked when last checked." : "the stream failed its last check.") + "\n";
    line("Last changed in the directory", s.lastChange.substr(0, 10));  // the date part of ISO 8601
    line("Directory id", s.uuid);
  }
  if (fav >= 0) {
    line("In Favorites since", lib.favorites[(size_t)fav].added > 0 ? wd::isoDate(lib.favorites[(size_t)fav].added) : "");
    line("Note", lib.favorites[(size_t)fav].note);
  }
  return t;
}

}  // namespace

void showStationDetails(App& app, const wd::Station& st) {
  if (st.empty()) return;
  enum { IDT = 100, IDPLAY = 101, IDFAV = 102, IDWEB = 103, IDCOPY = 104 };
  std::wstring name = u16(app.core.library().displayName(st));
  DlgBuilder b(L"Station Details: " + name, 360, 196);
  b.item(kEdit, L"", IDT, 7, 7, 346, 156,
         WS_TABSTOP | WS_VSCROLL | WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
  b.item(kButton, L"Play", IDPLAY, 7, 172, 44, 15, WS_TABSTOP | BS_PUSHBUTTON);
  b.item(kButton, L"Add to Favorites", IDFAV, 55, 172, 84, 15, WS_TABSTOP | BS_PUSHBUTTON);
  b.item(kButton, L"Open Website", IDWEB, 143, 172, 64, 15, WS_TABSTOP | BS_PUSHBUTTON);
  b.item(kButton, L"Copy Stream Address", IDCOPY, 211, 172, 88, 15, WS_TABSTOP | BS_PUSHBUTTON);
  b.item(kButton, L"Close", IDCANCEL, 303, 172, 50, 15, WS_TABSTOP | BS_DEFPUSHBUTTON);
  wd::Station s = st;
  runDialog(app.main, b, [&app, s](HWND h, UINT m, WPARAM w, LPARAM) -> INT_PTR {
    auto favText = [&app, &s]() { return app.core.library().isFavorite(s) ? L"Remove from Favorites" : L"Add to Favorites"; };
    switch (m) {
      case WM_INITDIALOG:
        SetDlgItemTextW(h, IDT, withCrLf(detailsText(app, s)).c_str());
        app.setAccName(GetDlgItem(h, IDT), L"Station details");
        SetDlgItemTextW(h, IDFAV, favText());
        EnableWindow(GetDlgItem(h, IDWEB), !wd::trim(s.homepage).empty());
        focusText(h, IDT);
        return FALSE;
      case WM_COMMAND:
        switch (LOWORD(w)) {
          case IDPLAY:
            app.playStation(s);
            EndDialog(h, IDOK);
            return TRUE;
          case IDFAV:
            app.toggleFavorite(s);
            SetDlgItemTextW(h, IDFAV, favText());
            SetDlgItemTextW(h, IDT, withCrLf(detailsText(app, s)).c_str());
            return TRUE;
          case IDWEB: app.openWebsite(s); return TRUE;
          case IDCOPY: app.copyStreamAddress(s); return TRUE;
          case IDCANCEL:
          case IDOK: EndDialog(h, IDCANCEL); return TRUE;
        }
        break;
    }
    return FALSE;
  });
}

bool askFavoriteName(HWND owner, const std::wstring& current, std::wstring& out) {
  enum { IDE = 100 };
  DlgBuilder b(L"Rename Favorite", 250, 74);
  b.item(kStatic, L"Name", 0xFFFF, 7, 10, 40, 9, SS_LEFT);
  b.item(kEdit, L"", IDE, 50, 8, 193, 14, WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL);
  b.item(kStatic, L"Leave it empty to use the station's own name.", 0xFFFF, 50, 26, 193, 9, SS_LEFT);
  b.item(kButton, L"OK", IDOK, 139, 52, 50, 15, WS_TABSTOP | BS_DEFPUSHBUTTON);
  b.item(kButton, L"Cancel", IDCANCEL, 193, 52, 50, 15, WS_TABSTOP | BS_PUSHBUTTON);
  std::wstring result;
  INT_PTR r = runDialog(owner, b, [&current, &result](HWND h, UINT m, WPARAM w, LPARAM) -> INT_PTR {
    switch (m) {
      case WM_INITDIALOG: {
        HWND e = GetDlgItem(h, IDE);
        SendMessageW(e, EM_LIMITTEXT, 120, 0);
        SetWindowTextW(e, current.c_str());
        SetFocus(e);
        SendMessageW(e, EM_SETSEL, 0, -1);
        return FALSE;
      }
      case WM_COMMAND:
        if (LOWORD(w) == IDOK) {
          result = windowText(GetDlgItem(h, IDE));
          EndDialog(h, IDOK);
          return TRUE;
        }
        if (LOWORD(w) == IDCANCEL) {
          EndDialog(h, IDCANCEL);
          return TRUE;
        }
        break;
    }
    return FALSE;
  });
  if (r != IDOK) return false;
  out = result;
  return true;
}

void addStationByAddress(App& app, HWND owner) {
  enum { IDADDR = 100, IDNAME, IDPLAY, IDSTATUS };
  DlgBuilder b(L"Add Station by Address", 276, 150);
  b.item(kStatic,
         L"Type or paste the address of an internet radio stream, such as your own station. " + u16(wd::kAppName) +
             L" checks that it plays, then adds it to Favorites.",
         0xFFFF, 7, 7, 262, 18, SS_LEFT);
  b.item(kStatic, L"Stream &address:", 0xFFFF, 7, 32, 66, 9, SS_LEFT);
  b.item(kEdit, L"", IDADDR, 76, 30, 193, 14, WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL);
  b.item(kStatic, L"&Name (optional):", 0xFFFF, 7, 52, 66, 9, SS_LEFT);
  b.item(kEdit, L"", IDNAME, 76, 50, 193, 14, WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL);
  b.item(kButton, L"&Play it now", IDPLAY, 76, 70, 120, 10, WS_TABSTOP | BS_AUTOCHECKBOX);
  b.item(kStatic, L"", IDSTATUS, 7, 88, 262, 34, SS_LEFT);
  b.item(kButton, L"Add Station", IDOK, 159, 128, 56, 15, WS_TABSTOP | BS_DEFPUSHBUTTON);
  b.item(kButton, L"Cancel", IDCANCEL, 219, 128, 50, 15, WS_TABSTOP | BS_PUSHBUTTON);
  struct State {
    HWND dlg = nullptr;
    bool checking = false, closed = false;
    std::string failedAddress;  // the address that last didn't answer
    wd::Station failedStation;  // what is added anyway when Add Station is pressed again
  };
  auto st = std::make_shared<State>();
  App* a = &app;
  auto setStatus = [a](HWND h, const std::string& text) {
    SetDlgItemTextW(h, IDSTATUS, u16(text).c_str());
    a->announce(text);
  };
  runDialog(owner, b, [a, st, setStatus](HWND h, UINT m, WPARAM w, LPARAM) -> INT_PTR {
    switch (m) {
      case WM_INITDIALOG:
        st->dlg = h;
        SendDlgItemMessageW(h, IDADDR, EM_LIMITTEXT, 2000, 0);
        SendDlgItemMessageW(h, IDNAME, EM_LIMITTEXT, 120, 0);
        SendDlgItemMessageW(h, IDADDR, EM_SETCUEBANNER, TRUE, (LPARAM)L"http://radio.example.com:8000/live");
        CheckDlgButton(h, IDPLAY, BST_CHECKED);
        a->setAccName(GetDlgItem(h, IDADDR), L"Stream address");
        a->setAccName(GetDlgItem(h, IDNAME), L"Name, optional");
        SetFocus(GetDlgItem(h, IDADDR));
        return FALSE;
      case WM_COMMAND:
        if (LOWORD(w) == IDOK) {
          if (st->checking || st->closed) return TRUE;
          std::string typed = u8(windowText(GetDlgItem(h, IDADDR)));
          std::string name = u8(windowText(GetDlgItem(h, IDNAME)));
          bool play = IsDlgButtonChecked(h, IDPLAY) == BST_CHECKED;
          if (!st->failedAddress.empty() && typed == st->failedAddress) {  // pressed again: add it anyway
            wd::Station s = st->failedStation;
            if (!wd::cleanText(name).empty()) s.name = wd::cleanText(name);
            st->closed = true;
            EndDialog(h, IDOK);
            a->core.addStationByAddress(s, play);
            return TRUE;
          }
          st->checking = true;
          setStatus(h, "Checking the stream...");
          a->core.checkStreamAddress(typed, name, [a, st, setStatus, typed, play](const wd::AppCore::AddressCheck& r) {
            st->checking = false;
            if (st->closed || !st->dlg) return;
            HWND d = st->dlg;
            if (r.ok) {
              st->closed = true;
              EndDialog(d, IDOK);
              a->core.addStationByAddress(r.station, play);
              return;
            }
            if (r.station.empty()) {  // not an address at all
              setStatus(d, r.error);
              SetFocus(GetDlgItem(d, IDADDR));
              return;
            }
            st->failedAddress = typed;
            st->failedStation = r.station;
            setStatus(d, r.error + " Check the address, or press Add Station again to add it anyway.");
          });
          return TRUE;
        }
        if (LOWORD(w) == IDCANCEL) {
          st->closed = true;
          EndDialog(h, IDCANCEL);
          return TRUE;
        }
        break;
    }
    return FALSE;
  });
  st->closed = true;
}

void showHelp(HWND owner, const std::string& text) {
  enum { IDT = 100 };
  DlgBuilder b(u16(wd::kAppName) + L" Help", 400, 276);
  b.item(kEdit, L"", IDT, 7, 7, 386, 240, WS_TABSTOP | WS_VSCROLL | WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
  b.item(kButton, L"Close", IDCANCEL, 343, 254, 50, 15, WS_TABSTOP | BS_DEFPUSHBUTTON);
  std::wstring body = withCrLf(text);
  runDialog(owner, b, [&body](HWND h, UINT m, WPARAM w, LPARAM) -> INT_PTR {
    switch (m) {
      case WM_INITDIALOG:
        SetDlgItemTextW(h, IDT, body.c_str());
        if (g_app) g_app->setAccName(GetDlgItem(h, IDT), L"Help");
        focusText(h, IDT);
        return FALSE;
      case WM_COMMAND:
        if (LOWORD(w) == IDCANCEL || LOWORD(w) == IDOK) {
          EndDialog(h, IDCANCEL);
          return TRUE;
        }
        break;
    }
    return FALSE;
  });
}

}  // namespace wdw
