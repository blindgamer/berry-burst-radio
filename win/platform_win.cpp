// Berry Burst Radio for Windows — platform layer: app data folder, region, networking start-up and the
// WinHTTP transport for https:// addresses (one hop; core/http.cpp follows redirects itself).
#include "win_common.h"

#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>

#include <atomic>
#include <cwctype>
#include <mutex>
#include <thread>

#include "common.h"
#include "platform.h"

namespace wdw {

std::wstring u16(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  if (n <= 0) {
    // Not valid UTF-8: fall back to Latin-1 so nothing is lost silently.
    std::wstring w;
    w.reserve(s.size());
    for (unsigned char c : s) w.push_back((wchar_t)c);
    return w;
  }
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
  return w;
}

std::string u8(const wchar_t* s, int len) {
  if (!s) return std::string();
  if (len < 0) len = (int)wcslen(s);
  if (len == 0) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, s, len, nullptr, 0, nullptr, nullptr);
  if (n <= 0) return std::string();
  std::string out((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s, len, &out[0], n, nullptr, nullptr);
  return out;
}

std::string u8(const std::wstring& s) { return u8(s.c_str(), (int)s.size()); }

static std::string systemMessage(DWORD code, HMODULE module) {
  wchar_t* buf = nullptr;
  DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS |
                (module ? FORMAT_MESSAGE_FROM_HMODULE : FORMAT_MESSAGE_FROM_SYSTEM);
  DWORD n = FormatMessageW(flags, module, code, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
  std::string text;
  if (n && buf) {
    text = u8(buf, (int)n);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '.'))
      text.pop_back();
  }
  if (buf) LocalFree(buf);
  return text;
}

std::string hrText(HRESULT hr) {
  std::string msg = systemMessage((DWORD)hr, nullptr);
  char head[32];
  snprintf(head, sizeof head, "0x%08lX", (unsigned long)hr);
  return msg.empty() ? std::string(head) : std::string(head) + " (" + msg + ")";
}

std::string winErrText(DWORD err) {
  std::string msg;
  if (err >= 12000 && err <= 12200) {  // WinHTTP errors live in winhttp.dll's message table
    msg = systemMessage(err, GetModuleHandleW(L"winhttp.dll"));
  }
  if (msg.empty()) msg = systemMessage(err, nullptr);
  char head[32];
  snprintf(head, sizeof head, "%lu", (unsigned long)err);
  return msg.empty() ? std::string("error ") + head : msg + " (" + head + ")";
}

std::wstring exeDir() {
  std::wstring path(32768, L'\0');
  DWORD n = GetModuleFileNameW(nullptr, &path[0], (DWORD)path.size());
  path.resize(n);
  size_t slash = path.find_last_of(L"\\/");
  if (slash != std::wstring::npos) path.resize(slash);
  return path;
}

}  // namespace wdw

using namespace wdw;

namespace wd {

std::string platformName() { return "Windows"; }

std::string platformAppDataDir() {
  static std::once_flag once;
  static std::string dirUtf8;
  std::call_once(once, [] {
    std::wstring dir;
    PWSTR p = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &p)) && p) dir = p;
    if (p) CoTaskMemFree(p);
    if (dir.empty()) {
      wchar_t buf[MAX_PATH];
      DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
      if (n > 0 && n < MAX_PATH) dir.assign(buf, n);
    }
    if (dir.empty()) dir = exeDir();
    dir += L"\\" + u16(wd::kAppName);
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
      wd::logf("Windows: could not create %s: %s", u8(dir).c_str(), winErrText(GetLastError()).c_str());
    dirUtf8 = u8(dir);
  });
  return dirUtf8;
}

std::string platformMusicFolder() {
  std::wstring dir;
  PWSTR p = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Music, KF_FLAG_CREATE, nullptr, &p)) && p) dir = p;
  if (p) CoTaskMemFree(p);
  if (dir.empty()) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) dir.assign(buf, n);
    dir += L"\\Music";
  }
  return u8(dir);
}

bool platformOpenFolder(const std::string& path) {
  makeDirs(path);
  return (INT_PTR)ShellExecuteW(nullptr, L"open", u16(path).c_str(), nullptr, nullptr, SW_SHOWNORMAL) > 32;
}

static std::string upperAscii(std::string s) {
  for (char& c : s)
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
  return s;
}

static bool isAlpha2(const wchar_t* s) {
  return s && iswalpha(s[0]) && iswalpha(s[1]) && s[2] == 0;
}

std::string platformCountryCode() {
  wchar_t buf[LOCALE_NAME_MAX_LENGTH] = {0};
  // Windows 10 1709+: the region chosen in Settings, as ISO 3166 (or "001" for the world).
  using GeoNameFn = int(WINAPI*)(LPWSTR, int);
  auto geoName = procAddress<GeoNameFn>(GetModuleHandleW(L"kernel32.dll"), "GetUserDefaultGeoName");
  if (geoName && geoName(buf, 16) > 0 && isAlpha2(buf)) return upperAscii(u8(buf));
  GEOID id = GetUserGeoID(GEOCLASS_NATION);
  if (id != GEOID_NOT_AVAILABLE) {
    buf[0] = 0;
    if (GetGeoInfoW(id, GEO_ISO2, buf, 16, 0) > 0 && isAlpha2(buf)) return upperAscii(u8(buf));
  }
  buf[0] = 0;
  if (GetUserDefaultLocaleName(buf, LOCALE_NAME_MAX_LENGTH) > 0) {
    std::wstring loc = buf;  // "en-US"
    size_t dash = loc.find_last_of(L'-');
    if (dash != std::wstring::npos && loc.size() - dash == 3 && isAlpha2(loc.c_str() + dash + 1))
      return upperAscii(u8(loc.substr(dash + 1)));
  }
  return std::string();
}

void platformInitNetworking() {
  static std::once_flag once;
  std::call_once(once, [] {
    WSADATA wsa;
    int r = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (r != 0) wd::logf("Windows: WSAStartup failed: %d", r);
  });
}

// ---------------------------------------------------------------------------------------------
// WinHTTP transport (https://)

namespace {

class WinHttpConn : public HttpConnection {
 public:
  ~WinHttpConn() override { closeAll(); }

  const HttpResponseHead& head() const override { return head_; }

  int read(uint8_t* buf, int maxBytes) override {
    if (maxBytes <= 0) return 0;
    HINTERNET h;
    {
      std::lock_guard<std::mutex> lk(m_);
      if (cancelled_ || !request_) {
        if (err_.empty()) err_ = "Cancelled";
        return -1;
      }
      h = request_;
      reading_ = true;
    }
    DWORD avail = 0, got = 0;
    BOOL ok = WinHttpQueryDataAvailable(h, &avail);  // blocks until data arrives (or the end)
    DWORD e = ok ? 0 : GetLastError();
    if (ok && avail > 0) {
      DWORD want = avail < (DWORD)maxBytes ? avail : (DWORD)maxBytes;
      ok = WinHttpReadData(h, buf, want, &got);
      if (!ok) e = GetLastError();
    }
    std::lock_guard<std::mutex> lk(m_);
    reading_ = false;
    if (cancelled_) {
      if (err_.empty()) err_ = "Cancelled";
      return -1;
    }
    if (!ok) {
      err_ = (e == ERROR_WINHTTP_TIMEOUT) ? "The station stopped sending data (timed out)"
                                          : "Connection lost: " + winErrText(e);
      return -1;
    }
    return (int)got;  // 0 = end of body
  }

  void cancel() override {
    std::lock_guard<std::mutex> lk(m_);
    cancelled_ = true;
    if (err_.empty()) err_ = "Cancelled";
    // Closing the request handle makes a blocked WinHttpQueryDataAvailable/ReadData return.
    if (request_) {
      WinHttpCloseHandle(request_);
      request_ = nullptr;
    }
  }

  std::string error() const override {
    std::lock_guard<std::mutex> lk(m_);
    return err_;
  }

  bool open(const HttpRequest& req, std::string& err, const std::atomic<bool>* cancelFlag) {
    UrlParts u;
    if (!parseUrl(req.url, u) || u.scheme != "https") {
      err = "Not an https address: " + req.url;
      return false;
    }
    std::wstring agent = u16(userAgent());
    session_ = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session_)  // older Windows 10 builds: no automatic proxy type
      session_ = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                             WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session_) {
      err = "Could not start WinHTTP: " + winErrText(GetLastError());
      return false;
    }
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(session_, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols)) {
      protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_1;
      WinHttpSetOption(session_, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols);
    }
    int ct = req.connectTimeoutMs > 0 ? req.connectTimeoutMs : 10000;
    int rt = req.readTimeoutMs > 0 ? req.readTimeoutMs : 15000;
    WinHttpSetTimeouts(session_, ct, ct, rt, rt);
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(session_, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);

    std::wstring host = u16(u.host);
    connect_ = WinHttpConnect(session_, host.c_str(), (INTERNET_PORT)(u.port > 0 ? u.port : 443), 0);
    if (!connect_) {
      err = "Could not reach " + u.host + ": " + winErrText(GetLastError());
      return false;
    }
    std::wstring method = u16(req.method.empty() ? std::string("GET") : req.method);
    std::wstring path = u16(asciiPath(u.path));
    HINTERNET r = WinHttpOpenRequest(connect_, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!r) {
      err = "Could not open the request: " + winErrText(GetLastError());
      return false;
    }
    {
      std::lock_guard<std::mutex> lk(m_);
      request_ = r;
    }
    WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable);

    std::string headers;
    bool hasContentType = false;
    for (auto& h : req.headers) {
      if (iequals(h.first, "user-agent")) continue;  // WinHttpOpen already sends ours
      if (iequals(h.first, "content-type")) hasContentType = true;
      headers += h.first + ": " + h.second + "\r\n";
    }
    if (!req.body.empty() && !hasContentType) headers += "Content-Type: application/x-www-form-urlencoded\r\n";
    std::wstring wheaders = u16(headers);
    if (!wheaders.empty() &&
        !WinHttpAddRequestHeaders(r, wheaders.c_str(), (DWORD)-1L, WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE))
      wd::logf("WinHTTP: could not add headers: %s", winErrText(GetLastError()).c_str());

    // Connecting and waiting for the response block; a watcher closes the request if the caller cancels.
    std::atomic<bool> phaseDone{false};
    std::thread watcher;
    if (cancelFlag) {
      watcher = std::thread([this, cancelFlag, &phaseDone] {
        while (!phaseDone.load()) {
          if (cancelFlag->load()) {
            cancel();
            return;
          }
          Sleep(30);
        }
      });
    }
    BOOL ok = WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                 req.body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)req.body.data(),
                                 (DWORD)req.body.size(), (DWORD)req.body.size(), 0);
    DWORD e = ok ? 0 : GetLastError();
    if (ok) {
      ok = WinHttpReceiveResponse(r, nullptr);
      if (!ok) e = GetLastError();
    }
    phaseDone = true;
    if (watcher.joinable()) watcher.join();
    if (cancelled_) {
      err = "Cancelled";
      return false;
    }
    if (!ok) {
      if (e == ERROR_WINHTTP_TIMEOUT)
        err = u.host + " did not answer in time";
      else if (e == ERROR_WINHTTP_NAME_NOT_RESOLVED)
        err = "Could not find the server " + u.host;
      else if (e == ERROR_WINHTTP_SECURE_FAILURE)
        err = u.host + " has a security certificate problem";
      else if (e == ERROR_WINHTTP_CANNOT_CONNECT)
        err = "Could not connect to " + u.host;
      else
        err = "Could not connect to " + u.host + ": " + winErrText(e);
      return false;
    }
    readHead(r);
    return true;
  }

 private:
  // WinHTTP converts the path to bytes itself; keep it ASCII by percent-encoding anything else.
  static std::string asciiPath(const std::string& p) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : p) {
      if (c <= 0x20 || c >= 0x7f) {
        out += '%';
        out += hex[c >> 4];
        out += hex[c & 15];
      } else {
        out += (char)c;
      }
    }
    return out.empty() ? std::string("/") : out;
  }

  void readHead(HINTERNET r) {
    DWORD status = 0, size = sizeof status;
    if (WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &size, WINHTTP_NO_HEADER_INDEX))
      head_.status = (int)status;
    DWORD bytes = 0;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER,
                        &bytes, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0) return;
    std::wstring raw(bytes / sizeof(wchar_t) + 1, L'\0');
    if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, &raw[0], &bytes,
                             WINHTTP_NO_HEADER_INDEX))
      return;
    raw.resize(bytes / sizeof(wchar_t));
    std::string text = u8(raw);
    size_t pos = 0;
    bool first = true;
    while (pos < text.size()) {
      size_t eol = text.find("\r\n", pos);
      if (eol == std::string::npos) eol = text.size();
      std::string line = text.substr(pos, eol - pos);
      pos = eol + 2;
      if (line.empty()) continue;
      if (first) {
        head_.statusLine = line;
        first = false;
        continue;
      }
      size_t colon = line.find(':');
      if (colon == std::string::npos) continue;
      head_.headers.emplace_back(toLower(trim(line.substr(0, colon))), trim(line.substr(colon + 1)));
    }
  }

  void closeAll() {
    std::lock_guard<std::mutex> lk(m_);
    if (request_) WinHttpCloseHandle(request_);
    if (connect_) WinHttpCloseHandle(connect_);
    if (session_) WinHttpCloseHandle(session_);
    request_ = connect_ = session_ = nullptr;
  }

  mutable std::mutex m_;
  HINTERNET session_ = nullptr, connect_ = nullptr, request_ = nullptr;
  std::atomic<bool> cancelled_{false};
  bool reading_ = false;
  HttpResponseHead head_;
  std::string err_;
};

}  // namespace

std::unique_ptr<HttpConnection> platformOpenHttps(const HttpRequest& req, std::string& err,
                                                  const std::atomic<bool>* cancel) {
  auto c = std::unique_ptr<WinHttpConn>(new WinHttpConn());
  if (!c->open(req, err, cancel)) return nullptr;
  return std::unique_ptr<HttpConnection>(c.release());
}

}  // namespace wd
