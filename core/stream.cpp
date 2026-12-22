// Station address -> compressed audio bytes. See stream.h.
#include "stream.h"

#include <algorithm>
#include <cstring>

#include "common.h"
#include "frames.h"
#include "ogg_vorbis.h"

namespace wd {

StreamSource::StreamSource() {}
StreamSource::~StreamSource() { cancel(); }

void StreamSource::cancel() {
  cancel_ = true;
  std::lock_guard<std::mutex> lk(connMutex_);
  if (conn_) conn_->cancel();
}

void StreamSource::setTitle(const std::string& t) {
  std::lock_guard<std::mutex> lk(titleMutex_);
  if (t != title_) {
    title_ = t;
    titleNew_ = true;
  }
}

bool StreamSource::takeTitle(std::string& title) {
  std::lock_guard<std::mutex> lk(titleMutex_);
  if (!titleNew_) return false;
  titleNew_ = false;
  title = title_;
  return true;
}

// ---------------- playlists ----------------
static bool isPlaylistType(const std::string& ct) {
  static const char* types[] = {"audio/x-scpls", "audio/scpls", "application/pls", "audio/x-mpegurl", "audio/mpegurl",
                                "application/x-mpegurl", "application/vnd.apple.mpegurl", "video/x-ms-asf",
                                "video/x-ms-asx", "audio/x-ms-wax", "application/xspf+xml", "application/pls+xml"};
  for (auto t : types)
    if (startsWith(ct, t)) return true;
  return false;
}

static bool looksLikePlaylistUrl(const std::string& url) {
  std::string u = toLower(url);
  size_t q = u.find('?');
  if (q != std::string::npos) u.resize(q);
  return endsWith(u, ".pls") || endsWith(u, ".m3u") || endsWith(u, ".m3u8") || endsWith(u, ".asx") ||
         endsWith(u, ".xspf") || endsWith(u, ".wax");
}

static bool isHlsText(const std::string& body) {
  return body.find("#EXT-X-TARGETDURATION") != std::string::npos || body.find("#EXT-X-STREAM-INF") != std::string::npos ||
         body.find("#EXT-X-MEDIA-SEQUENCE") != std::string::npos;
}

static std::vector<std::string> playlistEntries(const std::string& body, const std::string& base) {
  std::vector<std::string> out;
  auto add = [&](const std::string& raw) {
    std::string u = trim(raw);
    if (u.empty()) return;
    std::string full = resolveUrl(base, u);
    if (!startsWith(toLower(full), "http://") && !startsWith(toLower(full), "https://")) return;
    for (auto& o : out)
      if (o == full) return;
    out.push_back(full);
  };
  std::string low = toLower(body);
  if (low.find("[playlist]") != std::string::npos || low.find("file1=") != std::string::npos) {
    for (auto& line : split(body, '\n')) {
      std::string l = trim(line);
      std::string ll = toLower(l);
      if (startsWith(ll, "file")) {
        size_t eq = l.find('=');
        if (eq != std::string::npos) add(l.substr(eq + 1));
      }
    }
    return out;
  }
  if (low.find("<asx") != std::string::npos) {
    size_t p = 0;
    while ((p = low.find("href", p)) != std::string::npos) {
      size_t q1 = body.find_first_of("\"'", p);
      if (q1 == std::string::npos) break;
      size_t q2 = body.find(body[q1], q1 + 1);
      if (q2 == std::string::npos) break;
      std::string u = body.substr(q1 + 1, q2 - q1 - 1);
      if (startsWith(toLower(u), "mms://")) u = "http://" + u.substr(6);
      add(u);
      p = q2;
    }
    return out;
  }
  if (low.find("<playlist") != std::string::npos && low.find("<location>") != std::string::npos) {
    size_t p = 0;
    while ((p = low.find("<location>", p)) != std::string::npos) {
      size_t e = low.find("</location>", p);
      if (e == std::string::npos) break;
      add(body.substr(p + 10, e - p - 10));
      p = e;
    }
    return out;
  }
  for (auto& line : split(body, '\n')) {
    std::string l = trim(line);
    if (l.empty() || l[0] == '#') continue;
    add(l);
  }
  return out;
}

// ---------------- open ----------------
bool StreamSource::open(const std::string& url, const std::string& codecHint, const std::atomic<bool>* cancel,
                        std::string& err) {
  extCancel_ = cancel;
  if (!openCandidate(url, 0, err)) return false;
  if (hls_) return true;  // codec already detected from the first segment
  return detectCodec(codecHint, err);
}

bool StreamSource::openCandidate(const std::string& url, int depth, std::string& err) {
  if (cancelled()) {
    err = "Cancelled";
    return false;
  }
  if (depth > 4) {
    err = "The station's playlist points to more playlists than Berry Burst Radio follows";
    return false;
  }
  HttpRequest req;
  req.url = url;
  req.headers.push_back({"Icy-MetaData", "1"});
  req.connectTimeoutMs = 10000;
  req.readTimeoutMs = 15000;
  HttpOpenResult r = httpOpen(req, extCancel_);
  if (!r.conn) {
    err = r.error;
    return false;
  }
  int st = r.conn->head().status;
  if (st < 200 || st > 299) {
    if (st == 404 || st == 410)
      err = "The station's stream address no longer exists (error " + std::to_string(st) + ")";
    else if (st == 403)
      err = "The station's server refused to play (error 403)";
    else if (st == 503 || st == 502)
      err = "The station's server is full or down right now (error " + std::to_string(st) + ")";
    else
      err = "The station's server answered with error " + std::to_string(st);
    return false;
  }
  if (depth == 0) permanentMove_ = r.permanentMove;
  std::string ct = toLower(trim(r.conn->head().header("content-type")));
  size_t semi = ct.find(';');
  if (semi != std::string::npos) ct = trim(ct.substr(0, semi));

  bool playlist = isPlaylistType(ct) || ((ct.empty() || startsWith(ct, "text/") || ct == "application/octet-stream") &&
                                         looksLikePlaylistUrl(r.finalUrl));
  if (startsWith(ct, "text/html")) {
    err = "The station's address leads to a web page, not a radio stream";
    return false;
  }
  if (playlist || startsWith(ct, "text/plain")) {
    // Read the playlist (small). Plain text could also be a mislabelled stream: check the first bytes.
    std::string body;
    uint8_t buf[16384];
    while (body.size() < 512 * 1024) {
      int n = r.conn->read(buf, sizeof buf);
      if (n <= 0) break;
      body.append((const char*)buf, (size_t)n);
      if (!playlist && body.size() >= 4096) break;
    }
    if (!playlist && sniffAudio((const uint8_t*)body.data(), body.size(), nullptr) != Sniffed::Unknown) {
      // not a playlist after all: keep it as the start of the stream
      std::lock_guard<std::mutex> lk(connMutex_);
      conn_ = std::move(r.conn);
      finalUrl_ = r.finalUrl;
      contentType_ = ct;
      pending_ = body;
      pendingPos_ = 0;
      return true;
    }
    if (isHlsText(body)) return openHls(body, r.finalUrl, err);
    auto entries = playlistEntries(body, r.finalUrl);
    if (entries.empty()) {
      err = "The station's playlist is empty";
      return false;
    }
    std::string lastErr;
    for (auto& e : entries) {
      if (cancelled()) {
        err = "Cancelled";
        return false;
      }
      std::string e2;
      if (openCandidate(e, depth + 1, e2)) return true;
      lastErr = e2;
      logf("stream: playlist entry %s failed: %s", e.c_str(), e2.c_str());
    }
    err = lastErr;
    return false;
  }

  // An audio stream.
  const auto& h = r.conn->head();
  metaInt_ = atoi(h.header("icy-metaint").c_str());
  if (metaInt_ < 0 || metaInt_ > 1 << 20) metaInt_ = 0;
  untilMeta_ = metaInt_;
  icyName_ = cleanText(h.header("icy-name"));
  if (!validUtf8(icyName_)) icyName_ = latin1ToUtf8(icyName_);
  icyGenre_ = cleanText(h.header("icy-genre"));
  icyUrl_ = cleanText(h.header("icy-url"));
  icyBitrate_ = atoi(h.header("icy-br").c_str());
  contentType_ = ct;
  finalUrl_ = r.finalUrl;
  std::lock_guard<std::mutex> lk(connMutex_);
  conn_ = std::move(r.conn);
  return true;
}

bool StreamSource::detectCodec(const std::string& hint, std::string& err) {
  const std::string& ct = contentType_;
  if (ct == "audio/mpeg" || ct == "audio/mp3" || ct == "audio/x-mpeg" || ct == "audio/mpeg3" || ct == "audio/x-mp3") {
    codec_ = Codec::MP3;
  } else if (ct == "audio/aac" || ct == "audio/aacp" || ct == "audio/x-aac" || ct == "audio/x-aacp" ||
             ct == "audio/vnd.dlna.adts" || ct == "audio/adts") {
    codec_ = Codec::AAC;
  } else if (ct == "audio/opus") {
    err = "This station uses the Opus format, which Berry Burst Radio can't play yet";
    return false;
  } else if (ct == "audio/flac" || ct == "audio/x-flac") {
    err = "This station uses the FLAC format, which Berry Burst Radio can't play yet";
    return false;
  }
  // Sniff the first bytes to confirm (and to decide when the type is missing or generic).
  std::string head;
  if (pendingPos_ < pending_.size()) head = pending_.substr(pendingPos_);
  uint8_t buf[8192];
  int64_t deadline = monoMs() + 15000;
  while (head.size() < 16384 && monoMs() < deadline) {
    size_t off = 0;
    Sniffed s = sniffAudio((const uint8_t*)head.data(), head.size(), &off);
    if (s != Sniffed::Unknown && head.size() >= 2048) break;
    int n = readIcy(buf, sizeof buf);
    if (n <= 0) {
      if (head.empty()) {
        err = err_.empty() ? "The station sent no audio" : err_;
        return false;
      }
      break;
    }
    head.append((const char*)buf, (size_t)n);
  }
  size_t off = 0;
  Sniffed s = sniffAudio((const uint8_t*)head.data(), head.size(), &off);
  switch (s) {
    case Sniffed::MP3: codec_ = Codec::MP3; break;
    case Sniffed::AAC: codec_ = Codec::AAC; break;
    case Sniffed::Ogg: {
      // Ogg holds Vorbis (played here) or something else: its first page says which
      std::string what = oggCodecName((const uint8_t*)head.data() + off, head.size() - off);
      if (what == "vorbis" || ((what == "other" || what.empty()) && (ct.find("ogg") != std::string::npos ||
                                                                      ct.find("vorbis") != std::string::npos))) {
        codec_ = Codec::Vorbis;  // (joined in the middle of a song: the next one starts with what's needed)
        ogg_.reset(new OggWatcher());
        break;
      }
      if (what == "opus") err = "This station uses the Opus format (in Ogg), which Berry Burst Radio can't play yet";
      else if (what == "flac") err = "This station uses the FLAC format, which Berry Burst Radio can't play yet";
      else if (what == "speex") err = "This station uses the Speex format, which Berry Burst Radio can't play yet";
      else if (what == "theora") err = "This station's stream is video, which Berry Burst Radio can't play";
      else err = "Berry Burst Radio couldn't recognise what this station's Ogg stream holds";
      return false;
    }
    case Sniffed::Flac: err = "This station uses the FLAC format, which Berry Burst Radio can't play yet"; return false;
    case Sniffed::Mp4: err = "This station uses a video-style (MP4) stream Berry Burst Radio can't play yet"; return false;
    case Sniffed::Html: err = "The station's address leads to a web page, not a radio stream"; return false;
    case Sniffed::Unknown:
      if (codec_ == Codec::Unknown) {
        std::string hu = toLower(hint);
        if (hu.find("mp3") != std::string::npos) codec_ = Codec::MP3;
        else if (hu.find("aac") != std::string::npos) codec_ = Codec::AAC;
      }
      if (codec_ == Codec::Unknown) {
        err = "Berry Burst Radio couldn't recognise this station's audio format";
        return false;
      }
      off = 0;
      break;
  }
  pending_ = head.substr(off);
  pendingPos_ = 0;
  logf("stream: %s codec=%s content-type=%s metaint=%d", finalUrl_.c_str(), codecLabel(codec_), ct.c_str(), metaInt_);
  return true;
}

// ---------------- ICY ----------------
int StreamSource::readIcy(uint8_t* buf, int maxBytes) {
  HttpConnection* c;
  {
    std::lock_guard<std::mutex> lk(connMutex_);
    c = conn_.get();
  }
  if (!c) return -1;
  auto readExact = [&](uint8_t* dst, int n) -> bool {
    int got = 0;
    while (got < n) {
      int r = c->read(dst + got, n - got);
      if (r <= 0) return false;
      got += r;
    }
    return true;
  };
  if (metaInt_ > 0 && untilMeta_ == 0) {
    uint8_t lenByte;
    if (!readExact(&lenByte, 1)) {
      err_ = c->error().empty() ? "The station stopped sending" : c->error();
      return -1;
    }
    int mlen = lenByte * 16;
    if (mlen > 0) {
      std::string meta((size_t)mlen, '\0');
      if (!readExact((uint8_t*)&meta[0], mlen)) {
        err_ = c->error().empty() ? "The station stopped sending" : c->error();
        return -1;
      }
      if (meta.find("StreamTitle=") != std::string::npos) setTitle(parseIcyTitle(meta));
    }
    untilMeta_ = metaInt_;
  }
  int want = maxBytes;
  if (metaInt_ > 0) want = std::min(want, untilMeta_);
  int n = c->read(buf, want);
  if (n < 0) {
    err_ = c->error().empty() ? "The connection was lost" : c->error();
    return -1;
  }
  if (n == 0) {
    err_ = "The station ended the stream";
    return 0;
  }
  if (metaInt_ > 0) untilMeta_ -= n;
  return n;
}

// ---------------- HLS ----------------
static std::string attr(const std::string& attrs, const std::string& name) {
  // NAME=value or NAME="value"
  size_t p = 0;
  std::string up = attrs;
  while ((p = up.find(name + "=", p)) != std::string::npos) {
    if (p > 0 && up[p - 1] != ',' && up[p - 1] != ':') {
      p += name.size();
      continue;
    }
    size_t v = p + name.size() + 1;
    if (v < up.size() && up[v] == '"') {
      size_t e = up.find('"', v + 1);
      return up.substr(v + 1, e == std::string::npos ? std::string::npos : e - v - 1);
    }
    size_t e = up.find(',', v);
    return up.substr(v, e == std::string::npos ? std::string::npos : e - v);
  }
  return std::string();
}

bool StreamSource::openHls(const std::string& body, const std::string& baseUrl, std::string& err) {
  hls_ = true;
  std::string mediaUrl = baseUrl;
  std::string mediaBody;
  if (body.find("#EXT-X-STREAM-INF") != std::string::npos) {
    struct Variant {
      std::string uri, codecs;
      int64_t bandwidth = 0;
    };
    std::vector<Variant> vs;
    std::string audioGroupUri;
    auto lines = split(body, '\n');
    for (size_t i = 0; i < lines.size(); ++i) {
      std::string l = trim(lines[i]);
      if (startsWith(l, "#EXT-X-STREAM-INF:")) {
        Variant v;
        std::string a = l.substr(18);
        v.bandwidth = atoll(attr(a, "BANDWIDTH").c_str());
        v.codecs = toLower(attr(a, "CODECS"));
        for (size_t j = i + 1; j < lines.size(); ++j) {
          std::string u = trim(lines[j]);
          if (u.empty() || u[0] == '#') continue;
          v.uri = resolveUrl(baseUrl, u);
          i = j;
          break;
        }
        if (!v.uri.empty()) vs.push_back(v);
      } else if (startsWith(l, "#EXT-X-MEDIA:") && l.find("TYPE=AUDIO") != std::string::npos) {
        std::string u = attr(l.substr(13), "URI");
        if (!u.empty() && audioGroupUri.empty()) audioGroupUri = resolveUrl(baseUrl, u);
      }
    }
    if (vs.empty() && audioGroupUri.empty()) {
      err = "The station's HLS playlist has no streams";
      return false;
    }
    // Prefer audio-only variants, the best one up to 320 kbps.
    const Variant* best = nullptr;
    bool anyAudioOnly = false;
    for (auto& v : vs)
      if (!v.codecs.empty() && v.codecs.find("avc") == std::string::npos && v.codecs.find("hvc") == std::string::npos)
        anyAudioOnly = true;
    for (auto& v : vs) {
      bool audioOnly = !v.codecs.empty() && v.codecs.find("avc") == std::string::npos && v.codecs.find("hvc") == std::string::npos;
      if (anyAudioOnly && !audioOnly) continue;
      if (!best) {
        best = &v;
        continue;
      }
      bool vOk = v.bandwidth <= 330000, bOk = best->bandwidth <= 330000;
      if (vOk && !bOk) best = &v;
      else if (vOk == bOk && (vOk ? v.bandwidth > best->bandwidth : v.bandwidth < best->bandwidth)) best = &v;
    }
    if (!anyAudioOnly && !audioGroupUri.empty())
      mediaUrl = audioGroupUri;
    else if (best)
      mediaUrl = best->uri;
    else
      mediaUrl = audioGroupUri;
    logf("hls: chose %s", mediaUrl.c_str());
  } else {
    mediaBody = body;
  }
  mediaUrl_ = mediaUrl;
  finalUrl_ = mediaUrl;
  if (!mediaBody.empty()) {
    // parse what we already have by pretending we just loaded it
    segments_.clear();
  }
  if (!loadMediaPlaylist(mediaUrl_, true, err)) return false;
  // Fetch the first segment now so the codec is known.
  while (nextSeg_ < segments_.size()) {
    Segment s = segments_[nextSeg_++];
    std::string e;
    if (fetchSegment(s, e)) {
      if (codec_ != Codec::Unknown) return true;
    } else if (cancelled()) {
      err = "Cancelled";
      return false;
    } else {
      err = e;
      if (e.find("can't play") != std::string::npos || e.find("encrypted") != std::string::npos) return false;
    }
  }
  if (err.empty()) err = "The station's HLS stream has no playable audio";
  return false;
}

bool StreamSource::loadMediaPlaylist(const std::string& url, bool first, std::string& err) {
  HttpRequest req;
  req.url = url;
  std::string body, finalUrl;
  if (!httpFetch(req, body, err, 4u << 20, nullptr, &finalUrl, extCancel_)) return false;
  lastReloadMs_ = monoMs();
  if (body.find("#EXT-X-MAP") != std::string::npos) {
    err = "This station uses a stream format (fragmented MP4) Berry Burst Radio can't play yet";
    return false;
  }
  if (body.find("METHOD=AES-128") != std::string::npos || body.find("METHOD=SAMPLE-AES") != std::string::npos) {
    err = "This station's stream is encrypted, so Berry Burst Radio can't play it";
    return false;
  }
  int64_t seq = 0;
  std::vector<Segment> list;
  double dur = 0;
  bool disc = false;
  for (auto& line : split(body, '\n')) {
    std::string l = trim(line);
    if (l.empty()) continue;
    if (startsWith(l, "#EXT-X-TARGETDURATION:")) {
      targetDuration_ = std::max(1.0, atof(l.c_str() + 22));
    } else if (startsWith(l, "#EXT-X-MEDIA-SEQUENCE:")) {
      seq = atoll(l.c_str() + 22);
    } else if (startsWith(l, "#EXTINF:")) {
      dur = atof(l.c_str() + 8);
    } else if (startsWith(l, "#EXT-X-DISCONTINUITY") && l.find("SEQUENCE") == std::string::npos) {
      disc = true;
    } else if (startsWith(l, "#EXT-X-ENDLIST")) {
      endList_ = true;
    } else if (l[0] != '#') {
      Segment s;
      s.uri = resolveUrl(finalUrl.empty() ? url : finalUrl, l);
      s.seq = seq++;
      s.duration = dur;
      s.discontinuity = disc;
      disc = false;
      dur = 0;
      list.push_back(s);
    }
  }
  if (list.empty()) {
    err = "The station's HLS playlist has no segments";
    return false;
  }
  if (first) {
    segments_ = list;
    nextSeg_ = endList_ ? 0 : (list.size() > 3 ? list.size() - 3 : 0);
    return true;
  }
  // Append only segments we haven't seen.
  std::vector<Segment> fresh;
  for (auto& s : list)
    if (s.seq > lastSeq_) fresh.push_back(s);
  if (!fresh.empty() && lastSeq_ >= 0 && fresh.front().seq > lastSeq_ + 1) {
    // We fell behind the live window: jump near the live edge.
    logf("hls: fell behind (last %lld, first available %lld)", (long long)lastSeq_, (long long)fresh.front().seq);
    if (fresh.size() > 3) fresh.erase(fresh.begin(), fresh.end() - 3);
    fresh.front().discontinuity = true;
  }
  segments_ = fresh;
  nextSeg_ = 0;
  return true;
}

bool StreamSource::fetchSegment(const Segment& s, std::string& err) {
  std::string data;
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (cancelled()) {
      err = "Cancelled";
      return false;
    }
    HttpRequest req;
    req.url = s.uri;
    req.readTimeoutMs = 20000;
    if (httpFetch(req, data, err, 16u << 20, nullptr, nullptr, extCancel_)) break;
    logf("hls: segment %lld failed (%s), attempt %d", (long long)s.seq, err.c_str(), attempt + 1);
    data.clear();
    if (attempt < 2) sleepMs(500);
  }
  if (data.empty()) return false;
  lastSeq_ = s.seq;
  if (s.discontinuity) pendingDisc_ = true;
  return processSegment(data, err);
}

bool StreamSource::processSegment(const std::string& data, std::string& err) {
  const uint8_t* p = (const uint8_t*)data.data();
  size_t n = data.size();
  std::string es;
  if (n >= 376 && p[0] == 0x47 && p[188] == 0x47) {
    tsDemux(p, n, es);
    if (audioStreamType_ == 0x11) {
      err = "This station uses an AAC variant (LATM) Berry Burst Radio can't play yet";
      return false;
    }
  } else {
    // Packed audio: leading ID3 tags (timestamps, sometimes titles), then ADTS/MP3 frames.
    size_t off = 0;
    for (;;) {
      long t = id3TagSize(p + off, n - off);
      if (t <= 0 || off + (size_t)t > n) break;
      std::string title = id3Title(p + off, (size_t)t);
      if (!title.empty()) setTitle(title);
      off += (size_t)t;
    }
    es.assign(data, off, std::string::npos);
  }
  if (es.empty()) return true;
  if (codec_ == Codec::Unknown) {
    size_t off = 0;
    Sniffed sn = sniffAudio((const uint8_t*)es.data(), es.size(), &off);
    if (sn == Sniffed::MP3) codec_ = Codec::MP3;
    else if (sn == Sniffed::AAC) codec_ = Codec::AAC;
    else if (sn == Sniffed::Mp4) {
      err = "This station uses a stream format (fragmented MP4) Berry Burst Radio can't play yet";
      return false;
    } else {
      err = "Berry Burst Radio couldn't recognise this station's audio format";
      return false;
    }
    es.erase(0, off);
  }
  if (pendingPos_ < pending_.size()) {
    pending_.erase(0, pendingPos_);
    pending_ += es;
  } else {
    pending_ = es;
  }
  pendingPos_ = 0;
  return true;
}

void StreamSource::tsDemux(const uint8_t* data, size_t len, std::string& out) {
  for (size_t i = 0; i + 188 <= len; i += 188) {
    const uint8_t* pk = data + i;
    if (pk[0] != 0x47) {
      // resync
      size_t j = i + 1;
      while (j + 188 <= len && data[j] != 0x47) ++j;
      i = j - 188;
      continue;
    }
    bool pusi = pk[1] & 0x40;
    int pid = ((pk[1] & 0x1F) << 8) | pk[2];
    int afc = (pk[3] >> 4) & 3;
    size_t off = 4;
    if (afc == 2 || afc == 0) continue;  // no payload
    if (afc == 3) off += 1 + pk[4];
    if (off >= 188) continue;
    const uint8_t* pl = pk + off;
    size_t pn = 188 - off;
    if (pid == 0) {  // PAT
      if (!pusi || pn < 1) continue;
      size_t ptr = pl[0];
      const uint8_t* sec = pl + 1 + ptr;
      if (1 + ptr + 8 > pn) continue;
      int secLen = ((sec[1] & 0x0F) << 8) | sec[2];
      size_t end = std::min<size_t>(3 + (size_t)secLen - 4, pn - 1 - ptr);
      for (size_t k = 8; k + 4 <= end; k += 4) {
        int prog = (sec[k] << 8) | sec[k + 1];
        int ppid = ((sec[k + 2] & 0x1F) << 8) | sec[k + 3];
        if (prog != 0) {
          pmtPid_ = ppid;
          break;
        }
      }
      continue;
    }
    if (pid == pmtPid_) {
      if (!pusi || pn < 1) continue;
      size_t ptr = pl[0];
      const uint8_t* sec = pl + 1 + ptr;
      if (1 + ptr + 12 > pn) continue;
      int secLen = ((sec[1] & 0x0F) << 8) | sec[2];
      int progInfoLen = ((sec[10] & 0x0F) << 8) | sec[11];
      size_t k = 12 + (size_t)progInfoLen;
      size_t end = std::min<size_t>(3 + (size_t)secLen - 4, pn - 1 - ptr);
      while (k + 5 <= end) {
        int st = sec[k];
        int epid = ((sec[k + 1] & 0x1F) << 8) | sec[k + 2];
        int esInfo = ((sec[k + 3] & 0x0F) << 8) | sec[k + 4];
        if (audioPid_ < 0 && (st == 0x0F || st == 0x03 || st == 0x04 || st == 0x11)) {
          audioPid_ = epid;
          audioStreamType_ = st;
        }
        k += 5 + (size_t)esInfo;
      }
      continue;
    }
    if (pid != audioPid_) continue;
    if (pusi) {
      // PES header
      if (pn < 9 || pl[0] != 0 || pl[1] != 0 || pl[2] != 1) continue;
      size_t hdr = 9 + pl[8];
      if (hdr >= pn) continue;
      out.append((const char*)pl + hdr, pn - hdr);
    } else {
      out.append((const char*)pl, pn);
    }
  }
}

// ---------------- read ----------------
int StreamSource::read(uint8_t* buf, int maxBytes, bool& discontinuity) {
  int n = readBytes(buf, maxBytes, discontinuity);
  if (n > 0 && ogg_) {  // Ogg Vorbis: the song titles are in the stream itself
    ogg_->feed(buf, (size_t)n);
    std::string t;
    if (ogg_->takeTitle(t)) setTitle(t);
  }
  return n;
}

int StreamSource::readBytes(uint8_t* buf, int maxBytes, bool& discontinuity) {
  discontinuity = false;
  for (;;) {
    if (cancelled()) {
      err_ = "Cancelled";
      return -1;
    }
    if (pendingPos_ < pending_.size()) {
      if (pendingDisc_) {
        discontinuity = true;
        pendingDisc_ = false;
      }
      int n = (int)std::min<size_t>((size_t)maxBytes, pending_.size() - pendingPos_);
      memcpy(buf, pending_.data() + pendingPos_, (size_t)n);
      pendingPos_ += (size_t)n;
      if (pendingPos_ >= pending_.size()) {
        pending_.clear();
        pendingPos_ = 0;
      }
      return n;
    }
    if (!hls_) return readIcy(buf, maxBytes);

    // HLS: next segment, or reload the playlist when we've caught up with the live edge.
    if (nextSeg_ < segments_.size()) {
      Segment s = segments_[nextSeg_++];
      std::string e;
      if (!fetchSegment(s, e)) {
        if (cancelled()) {
          err_ = "Cancelled";
          return -1;
        }
        if (e.find("can't play") != std::string::npos) {
          err_ = e;
          return -1;
        }
        pendingDisc_ = true;  // skipped a segment
        if (++reloadFailures_ > 6) {
          err_ = e.empty() ? "The station's stream stopped" : e;
          return -1;
        }
      } else {
        reloadFailures_ = 0;
      }
      continue;
    }
    if (endList_) {
      err_ = "The station's stream ended";
      return 0;
    }
    int64_t waitUntil = lastReloadMs_ + (int64_t)(std::max(1.0, targetDuration_ / 2) * 1000);
    while (monoMs() < waitUntil) {
      if (cancelled()) {
        err_ = "Cancelled";
        return -1;
      }
      sleepMs(100);
    }
    std::string e;
    if (!loadMediaPlaylist(mediaUrl_, false, e)) {
      if (cancelled()) {
        err_ = "Cancelled";
        return -1;
      }
      if (e.find("can't play") != std::string::npos || e.find("encrypted") != std::string::npos) {
        err_ = e;
        return -1;
      }
      lastReloadMs_ = monoMs();
      if (++reloadFailures_ > 6) {
        err_ = e.empty() ? "The station's stream stopped" : e;
        return -1;
      }
    }
  }
}

bool normalizeStreamAddress(const std::string& typed, std::string& url, std::string& err) {
  std::string s = trim(typed);
  for (;;) {  // pasted with quotes or angle brackets around it
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\'') ||
                          (s.front() == '<' && s.back() == '>')))
      s = trim(s.substr(1, s.size() - 2));
    else
      break;
  }
  if (s.empty()) {
    err = "Type or paste the stream's address first.";
    return false;
  }
  size_t sep = s.find("://");
  std::string scheme = sep == std::string::npos ? std::string() : toLower(s.substr(0, sep));
  if (sep == std::string::npos) {
    if (s.find_first_of(" \t") != std::string::npos && s.find('.') == std::string::npos) {
      err = "That doesn't look like a web address. A stream's address looks like http://radio.example.com:8000/live.";
      return false;
    }
    s = "http://" + s;
    sep = 4;
    scheme = "http";
  } else if (scheme == "icy" || scheme == "icyx") {
    scheme = "http";
  } else if (scheme == "icys") {
    scheme = "https";
  } else if (scheme != "http" && scheme != "https") {
    err = "Only web addresses (http or https) can be played here, not " + scheme + " addresses.";
    return false;
  }
  std::string rest = s.substr(sep + 3);
  size_t end = rest.find_first_of("/?#");
  std::string host = rest.substr(0, end);
  size_t at = host.rfind('@');
  if (at != std::string::npos) host = host.substr(at + 1);
  if (host.empty() || host[0] == ':' || host.find_first_of(" \t<>\"") != std::string::npos) {
    err = "That doesn't look like a web address. A stream's address looks like http://radio.example.com:8000/live.";
    return false;
  }
  std::string out = scheme + "://";
  for (char c : rest) {
    if (c == ' ') out += "%20";
    else if ((unsigned char)c >= 0x20) out += c;
  }
  url = out;
  return true;
}

}  // namespace wd
