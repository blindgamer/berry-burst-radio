// Berry Burst Radio — Linux platform layer: app data folder (XDG), region (locale), https (libcurl, as on the
// Mac), MP3/AAC decoding and AAC encoding (FFmpeg's libavcodec), sound output (PulseAudio, which PipeWire also
// serves) and the Music folder (XDG user dirs).
#include <curl/curl.h>
#include <pulse/pulseaudio.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
}

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include "common.h"
#include "platform.h"

extern char** environ;

namespace wd {

std::string platformName() { return "Linux"; }

static std::string homeDir() {
  const char* h = getenv("HOME");
  return h && *h ? h : "/tmp";
}

static std::string xdgDir(const char* var, const char* fallback) {
  const char* v = getenv(var);
  if (v && *v == '/') return v;
  return homeDir() + "/" + fallback;
}

std::string platformAppDataDir() {
  std::string dir = xdgDir("XDG_DATA_HOME", ".local/share") + "/" + kAppName;
  makeDirs(dir);
  return dir;
}

std::string platformCountryCode() {
  // The region from the locale: "en_US.UTF-8" -> "US". LC_ALL wins, then LC_MESSAGES, then LANG.
  for (const char* var : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
    const char* v = getenv(var);
    if (!v || !*v) continue;
    std::string s = v;
    size_t us = s.find('_');
    if (us == std::string::npos || us + 3 > s.size()) continue;
    std::string cc = s.substr(us + 1, 2);
    if (isalpha((unsigned char)cc[0]) && isalpha((unsigned char)cc[1])) for (char& ch : cc) ch = (char)toupper((unsigned char)ch);
    return cc;
  }
  return "";
}

void platformInitNetworking() {
  static std::once_flag once;
  std::call_once(once, [] {
    signal(SIGPIPE, SIG_IGN);
    curl_global_init(CURL_GLOBAL_DEFAULT);
  });
}

// ------------------------------------------------------------------------------------------------
// https via libcurl's multi interface, pulled from read() so no extra thread is needed (as on the Mac).
namespace {

class CurlConnection : public HttpConnection {
 public:
  ~CurlConnection() override {
    if (multi_ && easy_) curl_multi_remove_handle(multi_, easy_);
    if (easy_) curl_easy_cleanup(easy_);
    if (multi_) curl_multi_cleanup(multi_);
    if (headers_) curl_slist_free_all(headers_);
  }

  bool open(const HttpRequest& req, std::string& err, const std::atomic<bool>* cancel) {
    extCancel_ = cancel;
    readTimeoutMs_ = req.readTimeoutMs;
    multi_ = curl_multi_init();
    easy_ = curl_easy_init();
    if (!multi_ || !easy_) {
      err = "Couldn't start a secure connection";
      return false;
    }
    curl_easy_setopt(easy_, CURLOPT_URL, req.url.c_str());
    curl_easy_setopt(easy_, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(easy_, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy_, CURLOPT_USERAGENT, userAgent().c_str());
    curl_easy_setopt(easy_, CURLOPT_CONNECTTIMEOUT_MS, (long)req.connectTimeoutMs);
    curl_easy_setopt(easy_, CURLOPT_HEADERFUNCTION, &CurlConnection::headerCb);
    curl_easy_setopt(easy_, CURLOPT_HEADERDATA, this);
    curl_easy_setopt(easy_, CURLOPT_WRITEFUNCTION, &CurlConnection::writeCb);
    curl_easy_setopt(easy_, CURLOPT_WRITEDATA, this);
    curl_easy_setopt(easy_, CURLOPT_TCP_KEEPALIVE, 1L);
    // Some streaming servers answer "ICY 200 OK" over https too.
    curl_easy_setopt(easy_, CURLOPT_HTTP09_ALLOWED, 1L);
    for (auto& h : req.headers) headers_ = curl_slist_append(headers_, (h.first + ": " + h.second).c_str());
    if (headers_) curl_easy_setopt(easy_, CURLOPT_HTTPHEADER, headers_);
    if (req.method == "POST") {
      curl_easy_setopt(easy_, CURLOPT_POST, 1L);
      curl_easy_setopt(easy_, CURLOPT_POSTFIELDSIZE, (long)req.body.size());
      curl_easy_setopt(easy_, CURLOPT_COPYPOSTFIELDS, req.body.c_str());
    }
    curl_multi_add_handle(multi_, easy_);
    int64_t deadline = monoMs() + req.connectTimeoutMs + req.readTimeoutMs;
    while (!headDone_ && !finished_) {
      if (isCancelled()) {
        err = "Cancelled";
        return false;
      }
      if (monoMs() > deadline) {
        err = "Timed out waiting for the server";
        return false;
      }
      pump(200);
    }
    if (!headDone_) {
      err = errbufSet_ ? errbuf_ : "The secure connection failed";
      return false;
    }
    return true;
  }

  const HttpResponseHead& head() const override { return head_; }
  std::string error() const override { return err_; }
  void cancel() override {
    cancelled_ = true;
    if (multi_) curl_multi_wakeup(multi_);
  }

  int read(uint8_t* buf, int maxBytes) override {
    int64_t deadline = monoMs() + readTimeoutMs_;
    while (pos_ >= data_.size()) {
      data_.clear();
      pos_ = 0;
      if (isCancelled()) {
        err_ = "Cancelled";
        return -1;
      }
      if (finished_) {
        if (result_ == CURLE_OK) return 0;
        err_ = curlMessage();
        return -1;
      }
      if (monoMs() > deadline) {
        err_ = "The station stopped sending (timed out)";
        return -1;
      }
      pump(250);
    }
    int n = (int)std::min<size_t>((size_t)maxBytes, data_.size() - pos_);
    memcpy(buf, data_.data() + pos_, (size_t)n);
    pos_ += (size_t)n;
    return n;
  }

 private:
  bool isCancelled() const { return cancelled_.load() || (extCancel_ && extCancel_->load()); }

  std::string curlMessage() const {
    if (errbufSet_) return errbuf_;
    return std::string("The secure connection failed: ") + curl_easy_strerror(result_);
  }

  void pump(int waitMs) {
    int running = 0;
    curl_multi_perform(multi_, &running);
    int left = 0;
    while (CURLMsg* m = curl_multi_info_read(multi_, &left)) {
      if (m->msg == CURLMSG_DONE) {
        finished_ = true;
        result_ = m->data.result;
        if (result_ != CURLE_OK) {
          errbufSet_ = true;
          switch (result_) {
            case CURLE_COULDNT_RESOLVE_HOST: errbuf_ = "Couldn't find the station's server (the address lookup failed)"; break;
            case CURLE_COULDNT_CONNECT: errbuf_ = "The station's server refused the connection"; break;
            case CURLE_OPERATION_TIMEDOUT: errbuf_ = "Timed out connecting to the station's server"; break;
            case CURLE_SSL_CONNECT_ERROR:
            case CURLE_PEER_FAILED_VERIFICATION: errbuf_ = "The station's secure connection couldn't be verified"; break;
            default: errbuf_ = std::string("The connection failed: ") + curl_easy_strerror(result_); break;
          }
        }
      }
    }
    if (!finished_ && pos_ >= data_.size() && !(headDone_ && !data_.empty())) {
      int numfds = 0;
      curl_multi_poll(multi_, nullptr, 0, waitMs, &numfds);
    }
  }

  static size_t headerCb(char* p, size_t size, size_t n, void* ud) {
    CurlConnection* c = (CurlConnection*)ud;
    size_t len = size * n;
    std::string line(p, len);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    if (startsWith(line, "HTTP/") || startsWith(line, "ICY ")) {
      c->head_ = HttpResponseHead();  // a new response (e.g. after 100 Continue)
      c->head_.statusLine = line;
      size_t sp = line.find(' ');
      c->head_.status = sp == std::string::npos ? 0 : atoi(line.c_str() + sp + 1);
      c->headDone_ = false;
    } else if (line.empty()) {
      if (c->head_.status >= 200 || c->head_.status == 0) c->headDone_ = c->head_.status != 0;
    } else {
      size_t colon = line.find(':');
      if (colon != std::string::npos)
        c->head_.headers.emplace_back(toLower(trim(line.substr(0, colon))), trim(line.substr(colon + 1)));
    }
    return len;
  }

  static size_t writeCb(char* p, size_t size, size_t n, void* ud) {
    CurlConnection* c = (CurlConnection*)ud;
    if (c->isCancelled()) return 0;  // abort
    c->headDone_ = true;
    c->data_.insert(c->data_.end(), (uint8_t*)p, (uint8_t*)p + size * n);
    return size * n;
  }

  CURLM* multi_ = nullptr;
  CURL* easy_ = nullptr;
  curl_slist* headers_ = nullptr;
  const std::atomic<bool>* extCancel_ = nullptr;
  std::atomic<bool> cancelled_{false};
  HttpResponseHead head_;
  bool headDone_ = false;
  bool finished_ = false;
  CURLcode result_ = CURLE_OK;
  bool errbufSet_ = false;
  std::string errbuf_;
  std::string err_;
  std::vector<uint8_t> data_;
  size_t pos_ = 0;
  int readTimeoutMs_ = 15000;
};

}  // namespace

std::unique_ptr<HttpConnection> platformOpenHttps(const HttpRequest& req, std::string& err, const std::atomic<bool>* cancel) {
  platformInitNetworking();
  std::unique_ptr<CurlConnection> c(new CurlConnection());
  if (!c->open(req, err, cancel)) return nullptr;
  return std::unique_ptr<HttpConnection>(c.release());
}

// ------------------------------------------------------------------------------------------------
// Decoder: libavcodec's parser splits the MP3 / ADTS byte stream into frames, its decoder makes float PCM.
namespace {

class LinuxDecoder : public Decoder {
 public:
  ~LinuxDecoder() override { close(); }

  bool open(Codec codec, std::string& err) override {
    codec_ = codec;
    if (!openCodec(err)) return false;
    return true;
  }

  bool feed(const uint8_t* data, size_t len, const std::function<void(const PcmBlock&)>& out, std::string& err) override {
    if (!ctx_ || !parser_) {
      err = "decoder not open";
      return false;
    }
    while (len > 0) {
      uint8_t* frame = nullptr;
      int frameLen = 0;
      int used = av_parser_parse2(parser_, ctx_, &frame, &frameLen, data, (int)std::min<size_t>(len, 1 << 20),
                                  AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
      if (used < 0) {
        ++errors_;
        logf("decoder: parse error %d (#%d)", used, errors_);
        if (errors_ > 50) {
          err = "the audio data was damaged";
          return false;
        }
        reset();
        return true;
      }
      data += used;
      len -= (size_t)used;
      if (frameLen > 0) decodeFrame(frame, frameLen, out);
      if (used == 0 && frameLen == 0) break;
    }
    return true;
  }

  void reset() override {
    if (ctx_) avcodec_flush_buffers(ctx_);
    if (parser_) av_parser_close(parser_);
    parser_ = av_parser_init(codec_ == Codec::MP3 ? AV_CODEC_ID_MP3 : AV_CODEC_ID_AAC);
  }

  std::string formatName() const override {
    return formatName_.empty() ? (codec_ == Codec::MP3 ? "MP3" : "AAC") : formatName_;
  }

 private:
  bool openCodec(std::string& err) {
    close();
    AVCodecID id = codec_ == Codec::MP3 ? AV_CODEC_ID_MP3 : AV_CODEC_ID_AAC;
    // MP3 streams may really be MPEG layer 2; the parser tells, and the layer 2 decoder takes over below.
    const AVCodec* c = avcodec_find_decoder(id);
    if (!c) {
      err = "this computer's FFmpeg has no decoder for this format";
      return false;
    }
    ctx_ = avcodec_alloc_context3(c);
    if (!ctx_ || avcodec_open2(ctx_, c, nullptr) < 0) {
      err = "the audio decoder couldn't start";
      return false;
    }
    parser_ = av_parser_init(id);
    pkt_ = av_packet_alloc();
    frame_ = av_frame_alloc();
    if (!parser_ || !pkt_ || !frame_) {
      err = "the audio decoder couldn't start";
      return false;
    }
    return true;
  }

  void close() {
    if (parser_) av_parser_close(parser_);
    parser_ = nullptr;
    if (ctx_) avcodec_free_context(&ctx_);
    if (pkt_) av_packet_free(&pkt_);
    if (frame_) av_frame_free(&frame_);
  }

  void decodeFrame(uint8_t* data, int len, const std::function<void(const PcmBlock&)>& out) {
    pkt_->data = data;
    pkt_->size = len;
    int st = avcodec_send_packet(ctx_, pkt_);
    if (st < 0 && st != AVERROR(EAGAIN)) {
      ++errors_;
      if (errors_ % 20 == 1) logf("decoder: a damaged frame was skipped (%d)", st);
      return;
    }
    while (avcodec_receive_frame(ctx_, frame_) == 0) {
      emit(out);
      av_frame_unref(frame_);
    }
  }

  void emit(const std::function<void(const PcmBlock&)>& out) {
    int inCh = frame_->ch_layout.nb_channels;
    if (inCh <= 0 || frame_->nb_samples <= 0) return;
    int ch = std::min(2, inCh);
    int n = frame_->nb_samples;
    noteFormat(inCh);
    pcm_.resize((size_t)n * (size_t)ch);
    AVSampleFormat fmt = (AVSampleFormat)frame_->format;
    bool planar = av_sample_fmt_is_planar(fmt);
    AVSampleFormat packed = av_get_packed_sample_fmt(fmt);
    for (int c = 0; c < ch; ++c) {
      for (int i = 0; i < n; ++i) {
        const uint8_t* base = planar ? frame_->extended_data[c] : frame_->extended_data[0];
        size_t idx = planar ? (size_t)i : (size_t)i * (size_t)inCh + (size_t)c;
        float v = 0;
        switch (packed) {
          case AV_SAMPLE_FMT_FLT: v = ((const float*)base)[idx]; break;
          case AV_SAMPLE_FMT_S16: v = ((const int16_t*)base)[idx] / 32768.0f; break;
          case AV_SAMPLE_FMT_S32: v = (float)(((const int32_t*)base)[idx] / 2147483648.0); break;
          case AV_SAMPLE_FMT_DBL: v = (float)((const double*)base)[idx]; break;
          default: break;
        }
        pcm_[(size_t)i * (size_t)ch + (size_t)c] = v;
      }
    }
    PcmBlock b;
    b.data = pcm_.data();
    b.frames = n;
    b.channels = ch;
    b.sampleRate = frame_->sample_rate;
    out(b);
  }

  void noteFormat(int inCh) {
    if (inCh == lastCh_ && frame_->sample_rate == lastRate_ && ctx_->profile == lastProfile_) return;
    lastCh_ = inCh;
    lastRate_ = frame_->sample_rate;
    lastProfile_ = ctx_->profile;
    if (codec_ == Codec::MP3) {
      formatName_ = "MP3";
    } else {
      switch (ctx_->profile) {
        case AV_PROFILE_AAC_HE: formatName_ = "HE-AAC"; break;
        case AV_PROFILE_AAC_HE_V2: formatName_ = "HE-AAC v2"; break;
        default: formatName_ = "AAC-LC"; break;
      }
    }
    logf("decoder: %s %d Hz %d ch", formatName_.c_str(), lastRate_, inCh);
  }

  Codec codec_ = Codec::Unknown;
  AVCodecContext* ctx_ = nullptr;
  AVCodecParserContext* parser_ = nullptr;
  AVPacket* pkt_ = nullptr;
  AVFrame* frame_ = nullptr;
  std::vector<float> pcm_;
  int errors_ = 0;
  int lastCh_ = 0, lastRate_ = 0, lastProfile_ = -99;
  std::string formatName_;
};

}  // namespace

std::unique_ptr<Decoder> platformCreateDecoder() { return std::unique_ptr<Decoder>(new LinuxDecoder()); }

// ------------------------------------------------------------------------------------------------
// Sound output: a PulseAudio playback stream at 48 kHz float stereo on the default output (PipeWire serves
// it too). The server converts to the device's rate and follows the default device when it changes; the
// stream is marked as music, so the screen reader's own sound is never touched.
namespace {

class LinuxAudioOutput : public AudioOutput {
 public:
  ~LinuxAudioOutput() override { stop(); }

  bool start(Render render, std::string& err) override {
    render_ = std::move(render);
    loop_ = pa_threaded_mainloop_new();
    if (!loop_) {
      err = "the sound output couldn't be opened";
      return false;
    }
    pa_proplist* props = pa_proplist_new();
    pa_proplist_sets(props, PA_PROP_APPLICATION_NAME, kAppName);
    pa_proplist_sets(props, PA_PROP_APPLICATION_ID, "berry-burst-radio");
    pa_proplist_sets(props, PA_PROP_APPLICATION_ICON_NAME, "berry-burst-radio");
    ctx_ = pa_context_new_with_proplist(pa_threaded_mainloop_get_api(loop_), kAppName, props);
    pa_proplist_free(props);
    if (!ctx_) {
      err = "the sound output couldn't be opened";
      return false;
    }
    pa_context_set_state_callback(ctx_, &LinuxAudioOutput::contextState, this);
    if (pa_context_connect(ctx_, nullptr, PA_CONTEXT_NOFLAGS, nullptr) < 0) {
      err = std::string("couldn't reach the sound server: ") + pa_strerror(pa_context_errno(ctx_));
      return false;
    }
    pa_threaded_mainloop_lock(loop_);
    if (pa_threaded_mainloop_start(loop_) < 0) {
      pa_threaded_mainloop_unlock(loop_);
      err = "the sound output couldn't start";
      return false;
    }
    started_ = true;
    for (;;) {
      pa_context_state_t s = pa_context_get_state(ctx_);
      if (s == PA_CONTEXT_READY) break;
      if (!PA_CONTEXT_IS_GOOD(s)) {
        err = std::string("couldn't reach the sound server: ") + pa_strerror(pa_context_errno(ctx_));
        pa_threaded_mainloop_unlock(loop_);
        return false;
      }
      pa_threaded_mainloop_wait(loop_);
    }
    pa_sample_spec spec;
    spec.format = PA_SAMPLE_FLOAT32NE;
    spec.rate = kRate;
    spec.channels = 2;
    pa_proplist* sp = pa_proplist_new();
    pa_proplist_sets(sp, PA_PROP_MEDIA_ROLE, "music");
    pa_proplist_sets(sp, PA_PROP_MEDIA_NAME, "Radio");
    stream_ = pa_stream_new_with_proplist(ctx_, "Radio", &spec, nullptr, sp);
    pa_proplist_free(sp);
    if (!stream_) {
      err = "the sound output refused the format";
      pa_threaded_mainloop_unlock(loop_);
      return false;
    }
    pa_stream_set_state_callback(stream_, &LinuxAudioOutput::streamState, this);
    pa_stream_set_write_callback(stream_, &LinuxAudioOutput::writeCb, this);
    pa_buffer_attr attr;
    attr.maxlength = (uint32_t)-1;
    attr.tlength = (uint32_t)pa_usec_to_bytes(100 * 1000, &spec);  // 100 ms: quick to start and stop
    attr.prebuf = (uint32_t)-1;
    attr.minreq = (uint32_t)pa_usec_to_bytes(20 * 1000, &spec);
    attr.fragsize = (uint32_t)-1;
    pa_stream_flags_t flags = (pa_stream_flags_t)(PA_STREAM_ADJUST_LATENCY | PA_STREAM_AUTO_TIMING_UPDATE);
    if (pa_stream_connect_playback(stream_, nullptr, &attr, flags, nullptr, nullptr) < 0) {
      err = std::string("the sound output couldn't start: ") + pa_strerror(pa_context_errno(ctx_));
      pa_threaded_mainloop_unlock(loop_);
      return false;
    }
    for (;;) {
      pa_stream_state_t s = pa_stream_get_state(stream_);
      if (s == PA_STREAM_READY) break;
      if (!PA_STREAM_IS_GOOD(s)) {
        err = std::string("the sound output couldn't start: ") + pa_strerror(pa_context_errno(ctx_));
        pa_threaded_mainloop_unlock(loop_);
        return false;
      }
      pa_threaded_mainloop_wait(loop_);
    }
    const char* dev = pa_stream_get_device_name(stream_);
    deviceName_ = dev ? dev : "Default output";
    if (dev) pa_operation_unref_safe(pa_context_get_sink_info_by_name(ctx_, dev, &LinuxAudioOutput::sinkInfo, this));
    pa_threaded_mainloop_unlock(loop_);
    return true;
  }

  void stop() override {
    if (!loop_) return;
    if (started_) pa_threaded_mainloop_lock(loop_);
    if (stream_) {
      pa_stream_set_write_callback(stream_, nullptr, nullptr);
      pa_stream_set_state_callback(stream_, nullptr, nullptr);
      pa_stream_disconnect(stream_);
      pa_stream_unref(stream_);
      stream_ = nullptr;
    }
    if (ctx_) {
      pa_context_set_state_callback(ctx_, nullptr, nullptr);
      pa_context_disconnect(ctx_);
      pa_context_unref(ctx_);
      ctx_ = nullptr;
    }
    if (started_) {
      pa_threaded_mainloop_unlock(loop_);
      pa_threaded_mainloop_stop(loop_);
    }
    pa_threaded_mainloop_free(loop_);
    loop_ = nullptr;
    started_ = false;
  }

  int sampleRate() const override { return kRate; }
  std::string deviceName() const override {
    std::lock_guard<std::mutex> lk(nameMutex_);
    return deviceName_;
  }

 private:
  static void pa_operation_unref_safe(pa_operation* o) {
    if (o) pa_operation_unref(o);
  }
  static void contextState(pa_context*, void* ud) { pa_threaded_mainloop_signal(((LinuxAudioOutput*)ud)->loop_, 0); }
  static void streamState(pa_stream*, void* ud) { pa_threaded_mainloop_signal(((LinuxAudioOutput*)ud)->loop_, 0); }
  static void sinkInfo(pa_context*, const pa_sink_info* i, int eol, void* ud) {
    auto* o = (LinuxAudioOutput*)ud;
    if (eol || !i || !i->description) return;
    std::lock_guard<std::mutex> lk(o->nameMutex_);
    o->deviceName_ = i->description;
  }
  static void writeCb(pa_stream* s, size_t nbytes, void* ud) {
    auto* o = (LinuxAudioOutput*)ud;
    while (nbytes >= 8) {
      void* buf = nullptr;
      size_t len = nbytes;
      if (pa_stream_begin_write(s, &buf, &len) < 0 || !buf || len < 8) return;
      int frames = (int)(len / 8);
      if (o->render_)
        o->render_((float*)buf, frames);
      else
        memset(buf, 0, (size_t)frames * 8);
      pa_stream_write(s, buf, (size_t)frames * 8, nullptr, 0, PA_SEEK_RELATIVE);
      nbytes -= (size_t)frames * 8;
    }
  }

  static const int kRate = 48000;
  pa_threaded_mainloop* loop_ = nullptr;
  pa_context* ctx_ = nullptr;
  pa_stream* stream_ = nullptr;
  bool started_ = false;
  Render render_;
  mutable std::mutex nameMutex_;
  std::string deviceName_ = "Default output";
};

}  // namespace

std::unique_ptr<AudioOutput> platformCreateAudioOutput() { return std::unique_ptr<AudioOutput>(new LinuxAudioOutput()); }

// ---------------- AAC encoding, for recordings saved as .m4a (FFmpeg's own AAC-LC encoder) ----------------
namespace {

class LinuxAacEncoder : public AacEncoder {
 public:
  ~LinuxAacEncoder() override {
    if (ctx_) avcodec_free_context(&ctx_);
    if (frame_) av_frame_free(&frame_);
    if (pkt_) av_packet_free(&pkt_);
  }

  bool open(int rate, int channels, int kbps, std::string& err) override {
    channels_ = std::max(1, std::min(2, channels));
    const AVCodec* c = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!c) {
      err = "this computer's FFmpeg has no AAC encoder";
      return false;
    }
    ctx_ = avcodec_alloc_context3(c);
    if (!ctx_) {
      err = "the AAC encoder couldn't start";
      return false;
    }
    ctx_->sample_rate = rate;
    ctx_->sample_fmt = AV_SAMPLE_FMT_FLTP;
    av_channel_layout_default(&ctx_->ch_layout, channels_);
    ctx_->bit_rate = (int64_t)kbps * 1000;
    ctx_->profile = AV_PROFILE_AAC_LOW;
    int st = avcodec_open2(ctx_, c, nullptr);
    if (st < 0) {
      err = format("the AAC encoder couldn't start (%d)", st);
      return false;
    }
    frameSize_ = ctx_->frame_size > 0 ? ctx_->frame_size : 1024;
    frame_ = av_frame_alloc();
    pkt_ = av_packet_alloc();
    if (!frame_ || !pkt_) {
      err = "the AAC encoder couldn't start";
      return false;
    }
    return true;
  }

  bool encode(const float* pcm, int frames, const Out& out, std::string& err) override {
    if (frames > 0) fifo_.insert(fifo_.end(), pcm, pcm + (size_t)frames * (size_t)channels_);
    while (fifo_.size() >= (size_t)frameSize_ * (size_t)channels_) {
      if (!sendFrame(fifo_.data(), frameSize_, out, err)) return false;
      fifo_.erase(fifo_.begin(), fifo_.begin() + (long)frameSize_ * channels_);
    }
    return true;
  }

  bool finish(const Out& out, std::string& err) override {
    if (!fifo_.empty()) {
      // The last frame, padded with silence.
      fifo_.resize((size_t)frameSize_ * (size_t)channels_, 0.0f);
      if (!sendFrame(fifo_.data(), frameSize_, out, err)) return false;
      fifo_.clear();
    }
    avcodec_send_frame(ctx_, nullptr);
    return drain(out, err);
  }

 private:
  bool sendFrame(const float* pcm, int n, const Out& out, std::string& err) {
    av_frame_unref(frame_);
    frame_->nb_samples = n;
    frame_->format = AV_SAMPLE_FMT_FLTP;
    frame_->sample_rate = ctx_->sample_rate;
    av_channel_layout_copy(&frame_->ch_layout, &ctx_->ch_layout);
    if (av_frame_get_buffer(frame_, 0) < 0) {
      err = "the AAC encoder ran out of memory";
      return false;
    }
    for (int c = 0; c < channels_; ++c) {
      float* dst = (float*)frame_->extended_data[c];
      for (int i = 0; i < n; ++i) dst[i] = pcm[(size_t)i * (size_t)channels_ + (size_t)c];
    }
    frame_->pts = pts_;
    pts_ += n;
    int st = avcodec_send_frame(ctx_, frame_);
    if (st < 0) {
      err = format("the AAC encoder stopped (%d)", st);
      return false;
    }
    return drain(out, err);
  }

  bool drain(const Out& out, std::string& err) {
    for (;;) {
      int st = avcodec_receive_packet(ctx_, pkt_);
      if (st == AVERROR(EAGAIN) || st == AVERROR_EOF) return true;
      if (st < 0) {
        err = format("the AAC encoder stopped (%d)", st);
        return false;
      }
      out(pkt_->data, (size_t)pkt_->size);
      av_packet_unref(pkt_);
    }
  }

  AVCodecContext* ctx_ = nullptr;
  AVFrame* frame_ = nullptr;
  AVPacket* pkt_ = nullptr;
  int channels_ = 2;
  int frameSize_ = 1024;
  int64_t pts_ = 0;
  std::vector<float> fifo_;
};

}  // namespace

std::unique_ptr<AacEncoder> platformCreateAacEncoder() { return std::unique_ptr<AacEncoder>(new LinuxAacEncoder()); }

std::string platformMusicFolder() {
  // XDG_MUSIC_DIR from ~/.config/user-dirs.dirs ("$HOME/Music"), else ~/Music.
  std::string cfg = xdgDir("XDG_CONFIG_HOME", ".config") + "/user-dirs.dirs";
  std::ifstream f(cfg);
  std::string line;
  while (std::getline(f, line)) {
    if (!startsWith(line, "XDG_MUSIC_DIR=")) continue;
    std::string v = line.substr(14);
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
    if (startsWith(v, "$HOME")) v = homeDir() + v.substr(5);
    if (!v.empty() && v[0] == '/' && v != homeDir() && v != homeDir() + "/") return v;
  }
  return homeDir() + "/Music";
}

bool platformOpenFolder(const std::string& path) {
  makeDirs(path);
  // xdg-open, detached: the file manager outlives Berry Burst Radio and is never waited for.
  pid_t pid = 0;
  const char* argv[] = {"xdg-open", path.c_str(), nullptr};
  if (posix_spawnp(&pid, "xdg-open", nullptr, nullptr, (char* const*)argv, environ) != 0) return false;
  // Reaped on a thread of its own so no zombie is left.
  std::thread([pid] {
    int st = 0;
    waitpid(pid, &st, 0);
  }).detach();
  return true;
}

}  // namespace wd
