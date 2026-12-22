// HTTP: URL helpers, redirect following, whole-body fetch.
#include "http.h"

#include <cctype>

#include "common.h"
#include "platform.h"

namespace wd {

std::string HttpResponseHead::header(const std::string& lowerName) const {
  for (auto& h : headers)
    if (h.first == lowerName) return h.second;
  return std::string();
}

// Percent-encodes spaces and non-ASCII bytes that some station addresses contain.
static std::string sanitizeUrlChars(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if (c <= 0x20 || c >= 0x7f || c == '"' || c == '<' || c == '>' || c == '\\' || c == '^' || c == '`' || c == '{' ||
        c == '|' || c == '}') {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    } else {
      out += (char)c;
    }
  }
  return out;
}

bool parseUrl(const std::string& urlIn, UrlParts& out) {
  std::string url = trim(urlIn);
  size_t se = url.find("://");
  if (se == std::string::npos) return false;
  out.scheme = toLower(url.substr(0, se));
  std::string rest = url.substr(se + 3);
  size_t hash = rest.find('#');
  if (hash != std::string::npos) rest.resize(hash);
  size_t slash = rest.find_first_of("/?");
  std::string hostport = slash == std::string::npos ? rest : rest.substr(0, slash);
  std::string path = slash == std::string::npos ? "/" : rest.substr(slash);
  if (!path.empty() && path[0] == '?') path = "/" + path;
  size_t at = hostport.rfind('@');
  if (at != std::string::npos) hostport = hostport.substr(at + 1);  // drop user:pass
  out.port = 0;
  if (!hostport.empty() && hostport[0] == '[') {
    size_t rb = hostport.find(']');
    if (rb == std::string::npos) return false;
    out.host = hostport.substr(1, rb - 1);
    if (rb + 1 < hostport.size() && hostport[rb + 1] == ':') out.port = atoi(hostport.c_str() + rb + 2);
  } else {
    size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
      out.host = hostport.substr(0, colon);
      out.port = atoi(hostport.c_str() + colon + 1);
    } else {
      out.host = hostport;
    }
  }
  if (out.host.empty()) return false;
  if (out.port <= 0 || out.port > 65535) out.port = (out.scheme == "https") ? 443 : 80;
  out.path = sanitizeUrlChars(path);
  return out.scheme == "http" || out.scheme == "https";
}

static std::string removeDotSegments(const std::string& path) {
  // path may carry a query
  std::string query;
  std::string p = path;
  size_t q = p.find('?');
  if (q != std::string::npos) {
    query = p.substr(q);
    p.resize(q);
  }
  std::vector<std::string> out;
  auto parts = split(p, '/');
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::string& s = parts[i];
    if (s == ".") {
      if (i + 1 == parts.size()) out.push_back("");
      continue;
    }
    if (s == "..") {
      if (out.size() > 1) out.pop_back();
      if (i + 1 == parts.size()) out.push_back("");
      continue;
    }
    out.push_back(s);
  }
  std::string r = join(out, "/");
  if (r.empty() || r[0] != '/') r = "/" + r;
  return r + query;
}

std::string resolveUrl(const std::string& base, const std::string& refIn) {
  std::string ref = trim(refIn);
  if (ref.empty()) return base;
  size_t se = ref.find("://");
  size_t firstSlash = ref.find('/');
  if (se != std::string::npos && (firstSlash == std::string::npos || se < firstSlash)) return ref;
  UrlParts b;
  if (!parseUrl(base, b)) return ref;
  std::string hostPart = b.host.find(':') != std::string::npos ? "[" + b.host + "]" : b.host;
  bool defPort = (b.scheme == "http" && b.port == 80) || (b.scheme == "https" && b.port == 443);
  std::string origin = b.scheme + "://" + hostPart + (defPort ? "" : ":" + std::to_string(b.port));
  if (startsWith(ref, "//")) return b.scheme + ":" + ref;
  if (ref[0] == '/') return origin + removeDotSegments(ref);
  if (ref[0] == '?') {
    std::string p = b.path;
    size_t q = p.find('?');
    if (q != std::string::npos) p.resize(q);
    return origin + p + ref;
  }
  std::string dir = b.path;
  size_t q = dir.find('?');
  if (q != std::string::npos) dir.resize(q);
  size_t ls = dir.rfind('/');
  dir = (ls == std::string::npos) ? "/" : dir.substr(0, ls + 1);
  return origin + removeDotSegments(dir + ref);
}

HttpOpenResult httpOpen(const HttpRequest& reqIn, const std::atomic<bool>* cancel) {
  HttpOpenResult res;
  HttpRequest req = reqIn;
  std::string url = trim(req.url);
  for (int hop = 0; hop < 8; ++hop) {
    if (cancel && cancel->load()) {
      res.error = "Cancelled";
      return res;
    }
    UrlParts u;
    if (!parseUrl(url, u)) {
      res.error = "That isn't a web address Berry Burst Radio can open: " + url;
      return res;
    }
    req.url = url;
    std::string err;
    std::unique_ptr<HttpConnection> c;
    if (u.scheme == "https")
      c = platformOpenHttps(req, err, cancel);
    else
      c = openPlainHttp(req, err, cancel);
    if (!c) {
      res.error = err.empty() ? "Couldn't connect" : err;
      return res;
    }
    int st = c->head().status;
    if (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) {
      std::string loc = c->head().header("location");
      if (loc.empty()) {
        res.error = "The server sent a redirect without an address";
        return res;
      }
      if (st == 301 || st == 308) res.permanentMove = true;
      if (st == 303 || ((st == 301 || st == 302) && req.method == "POST")) {
        req.method = "GET";
        req.body.clear();
      }
      std::string next = resolveUrl(url, loc);
      logf("http: %d redirect %s -> %s", st, url.c_str(), next.c_str());
      url = next;
      c.reset();
      continue;
    }
    res.conn = std::move(c);
    res.finalUrl = url;
    return res;
  }
  res.error = "Too many redirects";
  return res;
}

bool httpFetch(const HttpRequest& req, std::string& body, std::string& err, size_t maxBytes, int* status,
               std::string* finalUrl, const std::atomic<bool>* cancel) {
  body.clear();
  HttpOpenResult r = httpOpen(req, cancel);
  if (!r.conn) {
    err = r.error;
    return false;
  }
  if (finalUrl) *finalUrl = r.finalUrl;
  int st = r.conn->head().status;
  if (status) *status = st;
  if (st < 200 || st > 299) {
    err = format("The server answered %d", st);
    return false;
  }
  uint8_t buf[32768];
  for (;;) {
    if (cancel && cancel->load()) {
      err = "Cancelled";
      return false;
    }
    int n = r.conn->read(buf, sizeof buf);
    if (n == 0) break;
    if (n < 0) {
      err = r.conn->error();
      if (err.empty()) err = "The connection was lost";
      return false;
    }
    body.append((const char*)buf, (size_t)n);
    if (body.size() > maxBytes) {
      err = "The answer was too large";
      return false;
    }
  }
  return true;
}

}  // namespace wd
