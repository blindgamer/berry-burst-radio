// Berry Burst Radio for Windows — program entry: the window, or "--selftest" (no window: checks the
// whole chain, prints progress to the console it was started from and writes a report file).
#include "ui.h"

#include <shellapi.h>
#include <shlobj.h>

#include "platform.h"
#include "selftest.h"

namespace {

using namespace wdw;

// Progress lines for --selftest: to the console the exe was started from, or to a redirected file/pipe.
class ConsoleOut {
 public:
  ConsoleOut() {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD type = (h && h != INVALID_HANDLE_VALUE) ? GetFileType(h) : FILE_TYPE_UNKNOWN;
    if (type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE) {
      file_ = h;  // "Berry Burst Radio.exe --selftest > out.txt"
      return;
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
      attached_ = true;
      con_ = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_EXISTING, 0, nullptr);
      if (con_ == INVALID_HANDLE_VALUE) con_ = nullptr;
    }
  }
  ~ConsoleOut() {
    if (con_) CloseHandle(con_);
    if (attached_) FreeConsole();
  }
  void line(const std::string& s) {
    std::lock_guard<std::mutex> lk(m_);
    std::string t = s + "\r\n";
    DWORD n = 0;
    if (file_) {
      WriteFile(file_, t.data(), (DWORD)t.size(), &n, nullptr);
    } else if (con_) {
      std::wstring w = u16(t);
      WriteConsoleW(con_, w.c_str(), (DWORD)w.size(), &n, nullptr);
    }
  }

 private:
  std::mutex m_;
  HANDLE file_ = nullptr, con_ = nullptr;
  bool attached_ = false;
};

bool writeReport(const std::wstring& path, const std::string& report) {
  std::string data = "\xEF\xBB\xBF";  // UTF-8 with a byte order mark, so Notepad shows every character
  for (size_t i = 0; i < report.size(); ++i) {
    if (report[i] == '\n' && (i == 0 || report[i - 1] != '\r')) data += '\r';
    data += report[i];
  }
  HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (f == INVALID_HANDLE_VALUE) return false;
  DWORD n = 0;
  BOOL ok = WriteFile(f, data.data(), (DWORD)data.size(), &n, nullptr);
  CloseHandle(f);
  return ok && n == data.size();
}

int runSelfTestMode(bool withAudio, bool openReport) {
  ConsoleOut out;
  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  wd::platformInitNetworking();
  std::string dir = wd::platformAppDataDir();
  wd::makeDirs(dir);
  wd::setLogPath(wd::pathJoin(dir, std::string(wd::kAppName) + " self-test.log"));
  out.line(std::string(wd::kAppName) + " " + wd::kAppVersion + " self-test. This takes about a minute.");
  bool ok = false;
  std::string report = wd::runSelfTest([&out](const std::string& l) { out.line(l); }, ok, withAudio);

  std::wstring name = u16(wd::kAppName) + L" self-test.txt";
  std::wstring path = exeDir() + L"\\" + name;
  bool saved = writeReport(path, report);
  if (!saved) {  // the exe's folder may be read-only (Program Files, a zip preview): use the Desktop
    PWSTR desk = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desk)) && desk) {
      path = std::wstring(desk) + L"\\" + name;
      saved = writeReport(path, report);
    }
    if (desk) CoTaskMemFree(desk);
  }
  out.line(ok ? "Result: everything works." : "Result: some checks failed. Please send the report to the developer.");
  out.line(saved ? "Report saved to " + u8(path) : std::string("The report could not be saved."));
  if (SUCCEEDED(hr)) CoUninitialize();
  if (saved && openReport) {  // Self-test.cmd: show the report in the user's text editor
    HRESULT sta = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if ((INT_PTR)ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32)
      out.line("Open the report yourself: it could not be opened automatically.");
    if (SUCCEEDED(sta)) CoUninitialize();
  }
  return ok ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  bool selftest = false, noAudio = false, openReport = false;
  for (int i = 1; argv && i < argc; ++i) {
    std::wstring a = argv[i];
    if (a == L"--selftest" || a == L"/selftest" || a == L"-selftest") selftest = true;
    else if (a == L"--no-audio") noAudio = true;
    else if (a == L"--open-report") openReport = true;
  }
  if (argv) LocalFree(argv);
  if (selftest) return runSelfTestMode(!noAudio, openReport);

  // One window at a time: starting it again brings the open window forward.
  HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\BerryBurstRadio.SingleInstance");
  if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
    for (int i = 0; i < 20; ++i) {  // the first one may still be opening its window
      HWND w = FindWindowW(L"WorldDialMain", nullptr);
      if (w) {
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        break;
      }
      Sleep(100);
    }
    CloseHandle(mutex);
    return 0;
  }

  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  if (FAILED(hr)) wd::logf("Windows: CoInitializeEx on the window thread: %s", hrText(hr).c_str());
  int code = 1;
  {
    App app;
    if (app.init(inst, show)) {
      code = app.run();
    } else {
      std::wstring msg = u16(wd::kAppName) + L" could not open its window (" + u16(winErrText(GetLastError())) + L").";
      MessageBoxW(nullptr, msg.c_str(), u16(wd::kAppName).c_str(), MB_OK | MB_ICONERROR);
    }
  }
  if (SUCCEEDED(hr)) CoUninitialize();
  if (mutex) CloseHandle(mutex);
  return code;
}
