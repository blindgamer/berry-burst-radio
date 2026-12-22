// Berry Burst Radio — shared helpers.
#include "common.h"

#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "platform.h"

namespace wd {

std::string userAgent() { return std::string("BerryBurstRadio/") + kAppVersion + " (" + platformName() + ")"; }

// ---------------- strings ----------------
static bool isSpace(unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

std::string trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && isSpace((unsigned char)s[a])) ++a;
  while (b > a && isSpace((unsigned char)s[b - 1])) --b;
  return s.substr(a, b - a);
}

std::string cleanText(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  bool pendingSpace = false;
  for (size_t i = 0; i < s.size(); ++i) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x20 || c == 0x7f || c == ' ') {
      pendingSpace = !out.empty();
      continue;
    }
    // U+00A0 no-break space (C2 A0) counts as space
    if (c == 0xC2 && i + 1 < s.size() && (unsigned char)s[i + 1] == 0xA0) {
      pendingSpace = !out.empty();
      ++i;
      continue;
    }
    if (pendingSpace) out += ' ';
    pendingSpace = false;
    out += (char)c;
  }
  return out;
}

std::string toLower(std::string s) {
  for (auto& c : s)
    if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
  return s;
}

bool startsWith(const std::string& s, const std::string& p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool endsWith(const std::string& s, const std::string& p) {
  return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
bool iequals(const std::string& a, const std::string& b) { return a.size() == b.size() && toLower(a) == toLower(b); }
bool icontains(const std::string& hay, const std::string& needle) {
  if (needle.empty()) return true;
  return toLower(hay).find(toLower(needle)) != std::string::npos;
}

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t start = 0;
  for (;;) {
    size_t p = s.find(sep, start);
    if (p == std::string::npos) {
      out.push_back(s.substr(start));
      break;
    }
    out.push_back(s.substr(start, p - start));
    start = p + 1;
  }
  return out;
}

std::string join(const std::vector<std::string>& v, const std::string& sep) {
  std::string out;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) out += sep;
    out += v[i];
  }
  return out;
}

std::string urlEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

std::string format(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char buf[1024];
  va_list ap2;
  va_copy(ap2, ap);
  int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n < 0) {
    va_end(ap2);
    return std::string();
  }
  if (n < (int)sizeof buf) {
    va_end(ap2);
    return std::string(buf, (size_t)n);
  }
  std::string out((size_t)n + 1, '\0');
  vsnprintf(&out[0], out.size(), fmt, ap2);
  va_end(ap2);
  out.resize((size_t)n);
  return out;
}

std::string titleCase(const std::string& s) {
  std::string out = s;
  bool start = true;
  for (auto& c : out) {
    if (c == ' ' || c == '-' || c == '/' || c == '&' || c == '(') {
      start = true;
      continue;
    }
    if (start && c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    start = false;
  }
  return out;
}

// ---------------- time ----------------
int64_t monoMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
int64_t unixSeconds() { return (int64_t)time(nullptr); }
std::string isoDate(int64_t t) {
  time_t tt = (time_t)t;
  struct tm tmv;
#ifdef _WIN32
  localtime_s(&tmv, &tt);
#else
  localtime_r(&tt, &tmv);
#endif
  char buf[32];
  strftime(buf, sizeof buf, "%Y-%m-%d", &tmv);
  return buf;
}
std::string localTimeText(int64_t t, const char* fmt) {
  time_t tt = (time_t)t;
  struct tm tmv;
#ifdef _WIN32
  localtime_s(&tmv, &tt);
#else
  localtime_r(&tt, &tmv);
#endif
  char buf[64];
  strftime(buf, sizeof buf, fmt, &tmv);
  return buf;
}
void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// ---------------- files ----------------
#ifdef _WIN32
static std::wstring widen(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
  return w;
}
FILE* openFile(const std::string& path, const char* mode) {
  std::wstring wm = widen(mode);
  return _wfopen(widen(path).c_str(), wm.c_str());
}
bool fileExists(const std::string& path) { return GetFileAttributesW(widen(path).c_str()) != INVALID_FILE_ATTRIBUTES; }
bool removeFile(const std::string& path) { return DeleteFileW(widen(path).c_str()) != 0; }
bool removeEmptyFolder(const std::string& path) { return RemoveDirectoryW(widen(path).c_str()) != 0; }
bool seekFile(FILE* f, int64_t offset) { return _fseeki64(f, offset, SEEK_SET) == 0; }
#else
FILE* openFile(const std::string& path, const char* mode) { return fopen(path.c_str(), mode); }
bool fileExists(const std::string& path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0;
}
bool removeFile(const std::string& path) { return unlink(path.c_str()) == 0; }
bool removeEmptyFolder(const std::string& path) { return rmdir(path.c_str()) == 0; }
bool seekFile(FILE* f, int64_t offset) { return fseeko(f, (off_t)offset, SEEK_SET) == 0; }
#endif

std::string fileNameOf(const std::string& path) {
  size_t p = path.find_last_of("/\\");
  return p == std::string::npos ? path : path.substr(p + 1);
}

std::string safeFileName(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c < 0x20 || c == 0x7F) continue;
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
      out += c == ':' || c == '/' || c == '\\' || c == '|' ? '-' : c == '"' ? '\'' : ' ';
    else
      out += (char)c;
  }
  out = cleanText(out);
  while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();  // Windows drops these
  while (!out.empty() && out[0] == '.') out.erase(0, 1);                            // hidden on the Mac
  if (out.size() > 150) {  // keep whole UTF-8 characters
    size_t cut = 150;
    while (cut > 0 && ((unsigned char)out[cut] & 0xC0) == 0x80) --cut;
    out.resize(cut);
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
  }
  static const char* reserved[] = {"con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "lpt1", "lpt2", "lpt3"};
  for (auto r : reserved)
    if (toLower(out) == r) out += "_";
  return out.empty() ? std::string("Recording") : out;
}

bool readFile(const std::string& path, std::string& out) {
  FILE* f = openFile(path, "rb");
  if (!f) return false;
  out.clear();
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
  fclose(f);
  return true;
}

bool writeFileAtomic(const std::string& path, const std::string& data) {
  std::string tmp = path + ".tmp";
  FILE* f = openFile(tmp, "wb");
  if (!f) return false;
  bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
  ok = (fflush(f) == 0) && ok;
  fclose(f);
  if (!ok) return false;
#ifdef _WIN32
  return MoveFileExW(widen(tmp).c_str(), widen(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
  return rename(tmp.c_str(), path.c_str()) == 0;
#endif
}

bool makeDirs(const std::string& path) {
  if (path.empty()) return false;
  std::string cur;
  for (size_t i = 0; i < path.size(); ++i) {
    char c = path[i];
    cur += c;
    bool sep = (c == '/' || c == '\\');
    if ((sep && i > 0) || i + 1 == path.size()) {
      std::string d = cur;
      if (sep) d.pop_back();
      if (d.empty() || (d.size() == 2 && d[1] == ':')) continue;
#ifdef _WIN32
      CreateDirectoryW(widen(d).c_str(), nullptr);
#else
      mkdir(d.c_str(), 0755);
#endif
    }
  }
#ifdef _WIN32
  DWORD a = GetFileAttributesW(widen(path).c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
  struct stat st;
  return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

std::string pathJoin(const std::string& dir, const std::string& name) {
  if (dir.empty()) return name;
#ifdef _WIN32
  const char sep = '\\';
#else
  const char sep = '/';
#endif
  if (dir.back() == '/' || dir.back() == '\\') return dir + name;
  return dir + sep + name;
}

// ---------------- logging ----------------
static std::mutex g_logMutex;
static std::string g_logPath;
static FILE* g_logFile = nullptr;

void setLogPath(const std::string& path) {
  std::lock_guard<std::mutex> lk(g_logMutex);
  if (g_logFile) fclose(g_logFile);
  g_logFile = nullptr;
  g_logPath = path;
  // keep the previous run's log as .old
  std::string old = path + ".old";
#ifdef _WIN32
  MoveFileExW(widen(path).c_str(), widen(old).c_str(), MOVEFILE_REPLACE_EXISTING);
#else
  rename(path.c_str(), old.c_str());
#endif
  g_logFile = openFile(path, "w");
}

void logf(const char* fmt, ...) {
  char buf[2048];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  time_t t = time(nullptr);
  struct tm tmv;
#ifdef _WIN32
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  char ts[32];
  strftime(ts, sizeof ts, "%H:%M:%S", &tmv);
  std::lock_guard<std::mutex> lk(g_logMutex);
  if (g_logFile) {
    fprintf(g_logFile, "%s %s\n", ts, buf);
    fflush(g_logFile);
  }
#ifndef _WIN32
  fprintf(stderr, "%s %s\n", ts, buf);
#endif
}

// ---------------- WorkerPool ----------------
WorkerPool::WorkerPool(int threads) {
  for (int i = 0; i < threads; ++i) threads_.emplace_back([this] { loop(); });
}
WorkerPool::~WorkerPool() {
  {
    std::lock_guard<std::mutex> lk(m_);
    quit_ = true;
    q_.clear();
  }
  cv_.notify_all();
  for (auto& t : threads_)
    if (t.joinable()) t.join();
}
void WorkerPool::post(std::function<void()> job) {
  {
    std::lock_guard<std::mutex> lk(m_);
    if (quit_) return;
    q_.push_back(std::move(job));
  }
  cv_.notify_one();
}
void WorkerPool::loop() {
  for (;;) {
    std::function<void()> job;
    {
      std::unique_lock<std::mutex> lk(m_);
      cv_.wait(lk, [this] { return quit_ || !q_.empty(); });
      if (quit_) return;
      job = std::move(q_.front());
      q_.pop_front();
    }
    try {
      job();
    } catch (const std::exception& e) {
      logf("worker job threw: %s", e.what());
    } catch (...) {
      logf("worker job threw an unknown exception");
    }
  }
}

// ---------------- StereoRing ----------------
StereoRing::StereoRing(size_t capacityFrames) : buf_((capacityFrames + 1) * 2), cap_(capacityFrames + 1) {}

size_t StereoRing::available() const {
  size_t w = w_.load(std::memory_order_acquire), r = r_.load(std::memory_order_acquire);
  return (w + cap_ - r) % cap_;
}
size_t StereoRing::space() const { return cap_ - 1 - available(); }

size_t StereoRing::write(const float* src, size_t frames) {
  size_t w = w_.load(std::memory_order_relaxed);
  size_t r = r_.load(std::memory_order_acquire);
  size_t freeFrames = cap_ - 1 - ((w + cap_ - r) % cap_);
  if (frames > freeFrames) frames = freeFrames;
  for (size_t i = 0; i < frames;) {
    size_t chunk = std::min(frames - i, cap_ - w);
    memcpy(&buf_[w * 2], src + i * 2, chunk * 2 * sizeof(float));
    i += chunk;
    w = (w + chunk) % cap_;
  }
  w_.store(w, std::memory_order_release);
  return frames;
}

size_t StereoRing::read(float* dst, size_t frames) {
  size_t r = r_.load(std::memory_order_relaxed);
  size_t w = w_.load(std::memory_order_acquire);
  size_t avail = (w + cap_ - r) % cap_;
  if (frames > avail) frames = avail;
  for (size_t i = 0; i < frames;) {
    size_t chunk = std::min(frames - i, cap_ - r);
    memcpy(dst + i * 2, &buf_[r * 2], chunk * 2 * sizeof(float));
    i += chunk;
    r = (r + chunk) % cap_;
  }
  r_.store(r, std::memory_order_release);
  return frames;
}

void StereoRing::clear() { r_.store(w_.load(std::memory_order_acquire), std::memory_order_release); }

}  // namespace wd
