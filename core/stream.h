// Turns a station address into a stream of compressed audio bytes for the decoder:
// follows redirects and playlists (.pls/.m3u/.asx/.xspf), strips ICY (Shoutcast/Icecast) metadata
// and reads its song titles, and plays HLS (.m3u8) by fetching segments (ADTS AAC, MP3, MPEG-TS).
// Ogg Vorbis streams are passed on whole (pages and all); their song titles come from the stream's comment headers.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "decoder.h"
#include "http.h"

namespace wd {

class OggWatcher;

class StreamSource {
 public:
  StreamSource();
  ~StreamSource();
  // Blocking. codecHint is the directory's codec ("MP3", "AAC+") used only when sniffing is unsure.
  bool open(const std::string& url, const std::string& codecHint, const std::atomic<bool>* cancel, std::string& err);
  Codec codec() const { return codec_; }
  bool isHls() const { return hls_; }
  std::string finalUrl() const { return finalUrl_; }
  bool permanentMove() const { return permanentMove_; }
  std::string icyName() const { return icyName_; }
  std::string icyGenre() const { return icyGenre_; }
  std::string icyUrl() const { return icyUrl_; }  // the station's website, when the stream says
  int icyBitrate() const { return icyBitrate_; }
  std::string contentType() const { return contentType_; }

  // Compressed audio bytes. >0 bytes, 0 end of stream, <0 error (see error()).
  // discontinuity becomes true when the decoder should be reset before these bytes.
  int read(uint8_t* buf, int maxBytes, bool& discontinuity);
  bool takeTitle(std::string& title);  // true once per new title from the stream
  void cancel();                       // any thread
  std::string error() const { return err_; }

 private:
  struct Segment {
    std::string uri;
    int64_t seq = 0;
    double duration = 0;
    bool discontinuity = false;
  };
  bool openCandidate(const std::string& url, int depth, std::string& err);
  bool openHls(const std::string& playlistBody, const std::string& baseUrl, std::string& err);
  bool loadMediaPlaylist(const std::string& url, bool first, std::string& err);
  bool fetchSegment(const Segment& s, std::string& err);
  bool processSegment(const std::string& data, std::string& err);
  int readIcy(uint8_t* buf, int maxBytes);
  int readBytes(uint8_t* buf, int maxBytes, bool& discontinuity);
  bool detectCodec(const std::string& hint, std::string& err);
  void setTitle(const std::string& t);
  bool cancelled() const { return cancel_.load() || (extCancel_ && extCancel_->load()); }
  void tsDemux(const uint8_t* data, size_t len, std::string& out);

  std::atomic<bool> cancel_{false};
  const std::atomic<bool>* extCancel_ = nullptr;
  std::mutex connMutex_;
  std::unique_ptr<HttpConnection> conn_;
  Codec codec_ = Codec::Unknown;
  std::string finalUrl_, err_, icyName_, icyGenre_, icyUrl_, contentType_;
  int icyBitrate_ = 0;
  bool permanentMove_ = false;
  int metaInt_ = 0, untilMeta_ = 0;
  std::string pending_;  // bytes already read (sniffing / HLS segment) waiting to be returned
  size_t pendingPos_ = 0;
  bool pendingDisc_ = false;
  std::mutex titleMutex_;
  std::string title_;
  bool titleNew_ = false;
  // HLS
  bool hls_ = false;
  std::string mediaUrl_;
  std::vector<Segment> segments_;
  size_t nextSeg_ = 0;
  int64_t lastSeq_ = -1;
  double targetDuration_ = 6;
  bool endList_ = false;
  int64_t lastReloadMs_ = 0;
  int reloadFailures_ = 0;
  // MPEG-TS demux state
  int pmtPid_ = -1, audioPid_ = -1, audioStreamType_ = 0;
  std::string pesBuf_;
  std::unique_ptr<OggWatcher> ogg_;  // Ogg Vorbis: reads the song titles from the stream
};

// A stream address as someone typed or pasted it, made into one the player can open: spaces and quotes around it
// go, "icy://" becomes "http://", and an address with no "http://" gets one ("radio.example.com:8000/live").
// False, with a sentence in err, when it can't be a web address.
bool normalizeStreamAddress(const std::string& typed, std::string& url, std::string& err);

}  // namespace wd
