// Plain-socket HTTP/1.1 client for http:// addresses (shared by Mac and Windows).
// Accepts Shoutcast's "ICY 200 OK" status line and servers that send no headers at all.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstring>
#include <mutex>

#include "common.h"
#include "http.h"

namespace wd {

#ifdef _WIN32
typedef SOCKET sock_t;
static const sock_t kBadSock = INVALID_SOCKET;
static void closeSock(sock_t s) { closesocket(s); }
static int lastSockErr() { return WSAGetLastError(); }
static bool wouldBlock(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
static void setNonBlocking(sock_t s) {
  u_long one = 1;
  ioctlsocket(s, FIONBIO, &one);
}
// 1 ready, 0 timeout, -1 error
static int waitSock(sock_t s, bool forWrite, int ms) {
  fd_set fs, es;
  FD_ZERO(&fs);
  FD_ZERO(&es);
  FD_SET(s, &fs);
  FD_SET(s, &es);
  timeval tv{ms / 1000, (ms % 1000) * 1000};
  int r = select(0, forWrite ? nullptr : &fs, forWrite ? &fs : nullptr, &es, &tv);
  if (r < 0) return -1;
  if (r == 0) return 0;
  if (FD_ISSET(s, &es)) return forWrite ? -1 : 1;  // let recv report the error
  return 1;
}
#else
typedef int sock_t;
static const sock_t kBadSock = -1;
static void closeSock(sock_t s) { close(s); }
static int lastSockErr() { return errno; }
static bool wouldBlock(int e) { return e == EWOULDBLOCK || e == EAGAIN || e == EINPROGRESS; }
static void setNonBlocking(sock_t s) {
  int fl = fcntl(s, F_GETFL, 0);
  fcntl(s, F_SETFL, fl | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
}
static int waitSock(sock_t s, bool forWrite, int ms) {
  pollfd p{};
  p.fd = s;
  p.events = forWrite ? POLLOUT : POLLIN;
  int r = poll(&p, 1, ms);
  if (r < 0) return errno == EINTR ? 0 : -1;
  if (r == 0) return 0;
  if (forWrite && (p.revents & (POLLERR | POLLHUP)) && !(p.revents & POLLOUT)) return -1;
  return 1;
}
#endif

namespace {

class PlainConnection : public HttpConnection {
 public:
  PlainConnection(sock_t s, int readTimeoutMs) : s_(s), readTimeoutMs_(readTimeoutMs) {}
  ~PlainConnection() override {
    std::lock_guard<std::mutex> lk(m_);
    if (s_ != kBadSock) closeSock(s_);
    s_ = kBadSock;
  }
  const HttpResponseHead& head() const override { return head_; }
  std::string error() const override { return err_; }
  void cancel() override {
    cancelled_ = true;
    std::lock_guard<std::mutex> lk(m_);
    if (s_ != kBadSock) {
#ifdef _WIN32
      shutdown(s_, SD_BOTH);
#else
      shutdown(s_, SHUT_RDWR);
#endif
    }
  }

  // Reads and parses the status line and headers. Leftover body bytes stay in pending_.
  bool readHead(std::string& err) {
    std::string buf;
    char tmp[4096];
    size_t headerEnd = std::string::npos;
    size_t sepLen = 0;
    while (headerEnd == std::string::npos) {
      int n = rawRecv((uint8_t*)tmp, sizeof tmp);
      if (n <= 0) {
        err = n == 0 ? "The server closed the connection without answering" : (err_.empty() ? "No answer from the server" : err_);
        return false;
      }
      buf.append(tmp, (size_t)n);
      if (buf.size() >= 4 && !startsWith(buf, "HTTP") && !startsWith(buf, "ICY") && !startsWith(buf, "http") &&
          !startsWith(buf, "icy")) {
        // No status line (very old servers): everything is body.
        head_.status = 200;
        head_.statusLine = "(no status line)";
        pending_.assign(buf.begin(), buf.end());
        pendingPos_ = 0;
        mode_ = Mode::UntilClose;
        return true;
      }
      size_t a = buf.find("\r\n\r\n");
      size_t b = buf.find("\n\n");
      if (a != std::string::npos && (b == std::string::npos || a < b)) {
        headerEnd = a;
        sepLen = 4;
      } else if (b != std::string::npos) {
        headerEnd = b;
        sepLen = 2;
      }
      if (buf.size() > 65536 && headerEnd == std::string::npos) {
        err = "The server's answer was not understood";
        return false;
      }
    }
    std::string headText = buf.substr(0, headerEnd);
    pending_.assign(buf.begin() + (long)(headerEnd + sepLen), buf.end());
    pendingPos_ = 0;
    auto lines = split(headText, '\n');
    for (size_t i = 0; i < lines.size(); ++i) {
      std::string line = lines[i];
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (i == 0) {
        head_.statusLine = line;
        size_t sp = line.find(' ');
        head_.status = sp == std::string::npos ? 0 : atoi(line.c_str() + sp + 1);
        continue;
      }
      size_t colon = line.find(':');
      if (colon == std::string::npos) continue;
      head_.headers.emplace_back(toLower(trim(line.substr(0, colon))), trim(line.substr(colon + 1)));
    }
    if (head_.status <= 0) {
      err = "The server's answer was not understood: " + head_.statusLine;
      return false;
    }
    std::string te = toLower(head_.header("transfer-encoding"));
    std::string cl = head_.header("content-length");
    if (te.find("chunked") != std::string::npos) {
      mode_ = Mode::Chunked;
    } else if (!cl.empty()) {
      mode_ = Mode::Length;
      remaining_ = atoll(cl.c_str());
    } else {
      mode_ = Mode::UntilClose;
    }
    if (head_.status == 204 || head_.status == 304) {
      mode_ = Mode::Length;
      remaining_ = 0;
    }
    return true;
  }

  int read(uint8_t* buf, int maxBytes) override {
    if (maxBytes <= 0) return 0;
    switch (mode_) {
      case Mode::UntilClose: {
        int n = rawRecv(buf, maxBytes);
        return n;
      }
      case Mode::Length: {
        if (remaining_ <= 0) return 0;
        int want = (int)std::min<int64_t>(remaining_, maxBytes);
        int n = rawRecv(buf, want);
        if (n > 0) remaining_ -= n;
        if (n == 0) {
          err_ = "The connection closed early";
          return -1;
        }
        return n;
      }
      case Mode::Chunked: {
        if (chunkDone_) return 0;
        if (chunkLeft_ == 0) {
          std::string line;
          if (!readLine(line)) return -1;
          if (line.empty() && !firstChunk_) {  // CRLF after the previous chunk
            if (!readLine(line)) return -1;
          }
          firstChunk_ = false;
          chunkLeft_ = (int64_t)strtoll(line.c_str(), nullptr, 16);
          if (chunkLeft_ <= 0) {
            chunkDone_ = true;
            return 0;
          }
        }
        int want = (int)std::min<int64_t>(chunkLeft_, maxBytes);
        int n = rawRecv(buf, want);
        if (n == 0) {
          err_ = "The connection closed early";
          return -1;
        }
        if (n > 0) chunkLeft_ -= n;
        return n;
      }
    }
    return -1;
  }

  bool sendAll(const std::string& data, int timeoutMs) {
    size_t off = 0;
    int64_t deadline = monoMs() + timeoutMs;
    while (off < data.size()) {
      if (cancelled_) {
        err_ = "Cancelled";
        return false;
      }
      int r = waitSock(s_, true, 200);
      if (r < 0) {
        err_ = "The connection failed while sending";
        return false;
      }
      if (r == 0) {
        if (monoMs() > deadline) {
          err_ = "Timed out sending to the server";
          return false;
        }
        continue;
      }
#ifdef _WIN32
      int n = send(s_, data.data() + off, (int)(data.size() - off), 0);
#else
      ssize_t n = send(s_, data.data() + off, data.size() - off, 0);
#endif
      if (n < 0) {
        if (wouldBlock(lastSockErr())) continue;
        err_ = "The connection failed while sending";
        return false;
      }
      off += (size_t)n;
    }
    return true;
  }

 private:
  enum class Mode { UntilClose, Length, Chunked };

  // >0 bytes, 0 closed, -1 error/cancel/timeout
  int rawRecv(uint8_t* buf, int maxBytes) {
    if (pendingPos_ < pending_.size()) {
      int n = (int)std::min<size_t>((size_t)maxBytes, pending_.size() - pendingPos_);
      memcpy(buf, pending_.data() + pendingPos_, (size_t)n);
      pendingPos_ += (size_t)n;
      if (pendingPos_ >= pending_.size()) {
        pending_.clear();
        pendingPos_ = 0;
      }
      return n;
    }
    int64_t deadline = monoMs() + readTimeoutMs_;
    for (;;) {
      if (cancelled_) {
        err_ = "Cancelled";
        return -1;
      }
      int r = waitSock(s_, false, 250);
      if (r < 0) {
        err_ = "The connection failed";
        return -1;
      }
      if (r == 0) {
        if (monoMs() > deadline) {
          err_ = "The station stopped sending (timed out)";
          return -1;
        }
        continue;
      }
#ifdef _WIN32
      int n = recv(s_, (char*)buf, maxBytes, 0);
#else
      ssize_t n = recv(s_, buf, (size_t)maxBytes, 0);
#endif
      if (n > 0) return (int)n;
      if (n == 0) return 0;
      int e = lastSockErr();
      if (wouldBlock(e)) continue;
#ifndef _WIN32
      if (e == EINTR) continue;
#endif
      if (cancelled_) {
        err_ = "Cancelled";
        return -1;
      }
      err_ = "The connection was lost";
      return -1;
    }
  }

  bool readLine(std::string& line) {
    line.clear();
    uint8_t c;
    for (int i = 0; i < 1024; ++i) {
      int n = rawRecv(&c, 1);
      if (n <= 0) {
        if (err_.empty()) err_ = "The connection was lost";
        return false;
      }
      if (c == '\n') {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
      }
      line += (char)c;
    }
    err_ = "Bad chunked data";
    return false;
  }

  std::mutex m_;
  sock_t s_;
  int readTimeoutMs_;
  std::atomic<bool> cancelled_{false};
  HttpResponseHead head_;
  std::string err_;
  std::vector<uint8_t> pending_;
  size_t pendingPos_ = 0;
  Mode mode_ = Mode::UntilClose;
  int64_t remaining_ = 0;
  int64_t chunkLeft_ = 0;
  bool chunkDone_ = false;
  bool firstChunk_ = true;
};

std::string lookupError(int rc) {
  (void)rc;
  return "Couldn't find the station's server (the address lookup failed)";
}

}  // namespace

std::unique_ptr<HttpConnection> openPlainHttp(const HttpRequest& req, std::string& err, const std::atomic<bool>* cancel) {
  UrlParts u;
  if (!parseUrl(req.url, u) || u.scheme != "http") {
    err = "Not an http:// address";
    return nullptr;
  }
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_protocol = IPPROTO_TCP;
  addrinfo* list = nullptr;
  std::string port = std::to_string(u.port);
  int rc = getaddrinfo(u.host.c_str(), port.c_str(), &hints, &list);
  if (rc != 0 || !list) {
    err = lookupError(rc);
    return nullptr;
  }
  sock_t s = kBadSock;
  std::string lastErr = "Couldn't connect to the station's server";
  int64_t deadline = monoMs() + req.connectTimeoutMs;
  for (addrinfo* ai = list; ai && s == kBadSock; ai = ai->ai_next) {
    if (cancel && cancel->load()) break;
    sock_t t = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (t == kBadSock) continue;
    setNonBlocking(t);
    int one = 1;
    setsockopt(t, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof one);
    int r = connect(t, ai->ai_addr, (int)ai->ai_addrlen);
    if (r != 0 && !wouldBlock(lastSockErr())) {
      lastErr = "The station's server refused the connection";
      closeSock(t);
      continue;
    }
    bool ok = (r == 0);
    while (!ok) {
      if (cancel && cancel->load()) break;
      int remain = (int)(deadline - monoMs());
      if (remain <= 0) {
        lastErr = "Timed out connecting to the station's server";
        break;
      }
      int w = waitSock(t, true, std::min(remain, 250));
      if (w < 0) {
        lastErr = "The station's server refused the connection";
        break;
      }
      if (w == 0) continue;
      int soerr = 0;
      socklen_t len = sizeof soerr;
      getsockopt(t, SOL_SOCKET, SO_ERROR, (char*)&soerr, &len);
      if (soerr != 0) {
        lastErr = "The station's server refused the connection";
        break;
      }
      ok = true;
    }
    if (ok)
      s = t;
    else
      closeSock(t);
  }
  freeaddrinfo(list);
  if (cancel && cancel->load()) {
    if (s != kBadSock) closeSock(s);
    err = "Cancelled";
    return nullptr;
  }
  if (s == kBadSock) {
    err = lastErr;
    return nullptr;
  }

  auto conn = std::unique_ptr<PlainConnection>(new PlainConnection(s, req.readTimeoutMs));
  bool defPort = u.port == 80;
  std::string hostHeader = (u.host.find(':') != std::string::npos ? "[" + u.host + "]" : u.host) +
                           (defPort ? "" : ":" + std::to_string(u.port));
  std::string r = req.method + " " + u.path + " HTTP/1.1\r\n";
  r += "Host: " + hostHeader + "\r\n";
  r += "User-Agent: " + userAgent() + "\r\n";
  r += "Accept: */*\r\n";
  r += "Connection: close\r\n";
  for (auto& h : req.headers) r += h.first + ": " + h.second + "\r\n";
  if (req.method == "POST") {
    bool hasType = false;
    for (auto& h : req.headers)
      if (iequals(h.first, "Content-Type")) hasType = true;
    if (!hasType) r += "Content-Type: application/x-www-form-urlencoded\r\n";
    r += "Content-Length: " + std::to_string(req.body.size()) + "\r\n";
  }
  r += "\r\n";
  if (req.method == "POST") r += req.body;
  if (!conn->sendAll(r, req.connectTimeoutMs)) {
    err = conn->error();
    return nullptr;
  }
  if (!conn->readHead(err)) return nullptr;
  return std::unique_ptr<HttpConnection>(conn.release());
}

}  // namespace wd
