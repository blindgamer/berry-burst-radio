// Berry Burst Radio — shared core (Mac and Windows). Common helpers.
// All strings are UTF-8. Nothing in core/ may include platform headers (Windows.h, Cocoa).
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace wd {

constexpr const char* kAppName = "Berry Burst Radio";
constexpr const char* kAppVersion = "1.0.0";
std::string userAgent();  // "BerryBurstRadio/1.0.0 (Mac)" or "(Windows)"

// ---- strings ----
std::string trim(const std::string& s);
std::string cleanText(const std::string& s);  // trims; control chars and runs of whitespace become one space
std::string toLower(std::string s);
bool startsWith(const std::string& s, const std::string& prefix);
bool endsWith(const std::string& s, const std::string& suffix);
bool iequals(const std::string& a, const std::string& b);
bool icontains(const std::string& hay, const std::string& needle);
std::vector<std::string> split(const std::string& s, char sep);
std::string join(const std::vector<std::string>& v, const std::string& sep);
std::string urlEncode(const std::string& s);
std::string format(const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;
std::string titleCase(const std::string& s);  // "classic rock" -> "Classic Rock"

// ---- time ----
int64_t monoMs();       // steady clock, milliseconds
int64_t unixSeconds();  // wall clock
std::string isoDate(int64_t unixSec);  // "2026-12-11" (local time)
std::string localTimeText(int64_t unixSec, const char* strftimeFormat);  // local time, e.g. "%Y-%m-%d %H.%M"
void sleepMs(int ms);

// ---- logging (thread-safe). AppCore sets the file at start; also echoes to stderr. ----
void setLogPath(const std::string& path);
void logf(const char* fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// ---- files (UTF-8 paths, also on Windows) ----
bool readFile(const std::string& path, std::string& out);
bool writeFileAtomic(const std::string& path, const std::string& data);  // temp file + rename
bool makeDirs(const std::string& path);
std::string pathJoin(const std::string& dir, const std::string& name);
FILE* openFile(const std::string& path, const char* mode);
bool fileExists(const std::string& path);
bool removeFile(const std::string& path);
bool removeEmptyFolder(const std::string& path);  // false if it isn't empty (or isn't there)
bool seekFile(FILE* f, int64_t offsetFromStart);  // also past 2 GB
std::string fileNameOf(const std::string& path);    // the name after the last slash or backslash
std::string safeFileName(const std::string& s);     // without the characters Mac or Windows refuse in a name

// ---- background work ----
// Runs jobs on a few worker threads. A job's "done" part runs on the UI thread through the poster.
using UiPoster = std::function<void(std::function<void()>)>;
class WorkerPool {
 public:
  explicit WorkerPool(int threads = 3);
  ~WorkerPool();  // finishes running jobs, drops queued ones
  void post(std::function<void()> job);
 private:
  void loop();
  std::mutex m_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> q_;
  std::vector<std::thread> threads_;
  bool quit_ = false;
};

// Single-producer single-consumer ring of interleaved stereo float frames (lock-free).
class StereoRing {
 public:
  explicit StereoRing(size_t capacityFrames);
  size_t capacity() const { return cap_; }
  size_t available() const;   // frames ready to read
  size_t space() const;       // frames free to write
  size_t write(const float* stereo, size_t frames);  // producer thread
  size_t read(float* stereo, size_t frames);         // consumer thread
  void clear();  // only when neither side is running, or from the consumer with the producer paused
 private:
  std::vector<float> buf_;
  size_t cap_;
  std::atomic<size_t> w_{0}, r_{0};
};

}  // namespace wd
