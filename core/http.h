// HTTP client used for the station directory, playlists, HLS and the live audio streams.
//  - http://  : shared socket implementation (core/http_plain.cpp). Accepts "ICY 200 OK" status lines.
//  - https:// : platform TLS transport (platformOpenHttps in mac/ or win/), one hop, no automatic redirects.
// httpOpen() follows redirects itself (max 8) and reports permanent moves (301/308) so a station
// whose stream moved can be remembered at its new address.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace wd {

struct HttpRequest {
  std::string url;
  std::string method = "GET";  // GET or POST
  std::string body;            // POST body
  std::vector<std::pair<std::string, std::string>> headers;  // extra headers (User-Agent is added automatically)
  int connectTimeoutMs = 10000;
  int readTimeoutMs = 15000;   // a read that waits longer than this fails
};

struct HttpResponseHead {
  int status = 0;              // 200, 302, ... ("ICY 200 OK" gives 200)
  std::string statusLine;
  std::vector<std::pair<std::string, std::string>> headers;  // names lower-cased
  std::string header(const std::string& lowerName) const;     // "" if missing
};

// One open response (a single hop). read() blocks.
class HttpConnection {
 public:
  virtual ~HttpConnection() {}
  virtual const HttpResponseHead& head() const = 0;
  // Body bytes (chunked transfer is already decoded). >0 bytes read, 0 end of body, <0 error or cancelled.
  virtual int read(uint8_t* buf, int maxBytes) = 0;
  virtual void cancel() = 0;  // any thread; makes a blocked read() return <0 soon
  virtual std::string error() const = 0;
};

struct HttpOpenResult {
  std::unique_ptr<HttpConnection> conn;  // null on failure
  std::string finalUrl;                  // address that answered (after redirects)
  bool permanentMove = false;            // some hop was a 301 or 308
  std::string error;
};

// Opens url, following redirects. cancel (optional) aborts connecting when it becomes true.
HttpOpenResult httpOpen(const HttpRequest& req, const std::atomic<bool>* cancel = nullptr);

// Whole-body convenience (GET or POST). Fails if status is not 2xx or the body exceeds maxBytes.
bool httpFetch(const HttpRequest& req, std::string& body, std::string& err,
               size_t maxBytes = 8u << 20, int* status = nullptr, std::string* finalUrl = nullptr,
               const std::atomic<bool>* cancel = nullptr);

// Shared plain-socket transport (http:// only). One hop.
std::unique_ptr<HttpConnection> openPlainHttp(const HttpRequest& req, std::string& err,
                                              const std::atomic<bool>* cancel);

// URL helpers
struct UrlParts {
  std::string scheme;  // "http" / "https" (lower-case)
  std::string host;    // without brackets for IPv6
  int port = 0;        // default filled in (80/443)
  std::string path;    // path + query, starts with "/"
};
bool parseUrl(const std::string& url, UrlParts& out);
std::string resolveUrl(const std::string& base, const std::string& ref);  // relative Location / playlist entries

}  // namespace wd
