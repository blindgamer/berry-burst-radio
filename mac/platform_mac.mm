// Berry Burst Radio — Mac platform layer: app data folder, region, https (libcurl), MP3/AAC decoding
// (AudioFileStream + AudioConverter), sound output (default output AudioUnit), AAC encoding for recordings
// (AudioConverter) and the Music folder.
#import <AppKit/AppKit.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/CoreAudio.h>
#import <Foundation/Foundation.h>
#include <curl/curl.h>
#include <signal.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

#include "common.h"
#include "platform.h"

namespace wd {

std::string platformName() { return "Mac"; }

std::string platformAppDataDir() {
  @autoreleasepool {
    NSArray* dirs = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
    NSString* base = dirs.count ? dirs[0] : [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support"];
    NSString* dir = [base stringByAppendingPathComponent:@(kAppName)];
    NSFileManager* fm = [NSFileManager defaultManager];
    // The first test builds were called World Dial: bring their favorites and settings along.
    NSString* old = [base stringByAppendingPathComponent:@"World Dial"];
    if (![fm fileExistsAtPath:dir] && [fm fileExistsAtPath:old]) [fm moveItemAtPath:old toPath:dir error:nil];
    [fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    return std::string(dir.UTF8String);
  }
}

std::string platformCountryCode() {
  @autoreleasepool {
    NSString* cc = [[NSLocale currentLocale] objectForKey:NSLocaleCountryCode];
    return cc ? std::string(cc.uppercaseString.UTF8String) : std::string();
  }
}

void platformInitNetworking() {
  static std::once_flag once;
  std::call_once(once, [] {
    signal(SIGPIPE, SIG_IGN);
    curl_global_init(CURL_GLOBAL_DEFAULT);
  });
}

// ------------------------------------------------------------------------------------------------
// https via libcurl's multi interface, pulled from read() so no extra thread is needed.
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
      err = err_.empty() ? "The secure connection failed" : err_;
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
// Decoder: AudioFileStream parses MP3 / ADTS into packets, AudioConverter turns them into float PCM.
namespace {

const OSStatus kNoMoreData = 'wdND';

class MacDecoder : public Decoder {
 public:
  ~MacDecoder() override { close(); }

  bool open(Codec codec, std::string& err) override {
    codec_ = codec;
    OSStatus st = AudioFileStreamOpen(this, &MacDecoder::propertyProc, &MacDecoder::packetsProc,
                                      codec == Codec::MP3 ? kAudioFileMP3Type : kAudioFileAAC_ADTSType, &stream_);
    if (st != noErr) {
      err = format("the Mac's audio parser couldn't start (%d)", (int)st);
      return false;
    }
    return true;
  }

  bool feed(const uint8_t* data, size_t len, const std::function<void(const PcmBlock&)>& out, std::string& err) override {
    if (!stream_) {
      err = "decoder not open";
      return false;
    }
    out_ = &out;
    UInt32 flags = discontinuity_ ? kAudioFileStreamParseFlag_Discontinuity : 0;
    discontinuity_ = false;
    OSStatus st = AudioFileStreamParseBytes(stream_, (UInt32)len, data, flags);
    out_ = nullptr;
    if (st != noErr) {
      // Corrupt data: start the parser over and carry on.
      ++parseErrors_;
      logf("decoder: parse error %d (#%d)", (int)st, parseErrors_);
      if (parseErrors_ > 50) {
        err = format("the audio data was damaged (%d)", (int)st);
        return false;
      }
      reopenParser();
    }
    return true;
  }

  void reset() override {
    discontinuity_ = true;
    if (conv_) AudioConverterReset(conv_);
    packets_.clear();
  }

  std::string formatName() const override { return formatName_.empty() ? (codec_ == Codec::MP3 ? "MP3" : "AAC") : formatName_; }

 private:
  struct Packet {
    std::vector<uint8_t> bytes;
  };

  void close() {
    if (conv_) AudioConverterDispose(conv_);
    conv_ = nullptr;
    if (stream_) AudioFileStreamClose(stream_);
    stream_ = nullptr;
  }

  void reopenParser() {
    if (stream_) AudioFileStreamClose(stream_);
    stream_ = nullptr;
    AudioFileStreamOpen(this, &MacDecoder::propertyProc, &MacDecoder::packetsProc,
                        codec_ == Codec::MP3 ? kAudioFileMP3Type : kAudioFileAAC_ADTSType, &stream_);
    discontinuity_ = true;
  }

  static void propertyProc(void* ud, AudioFileStreamID stream, AudioFileStreamPropertyID prop, AudioFileStreamPropertyFlags*) {
    MacDecoder* d = (MacDecoder*)ud;
    if (prop != kAudioFileStreamProperty_ReadyToProducePackets) return;
    AudioStreamBasicDescription asbd{};
    UInt32 size = sizeof asbd;
    if (AudioFileStreamGetProperty(stream, kAudioFileStreamProperty_DataFormat, &size, &asbd) != noErr) return;
    // HE-AAC: the format list holds the richer formats; pick the best one the Mac can play.
    UInt32 listSize = 0;
    Boolean writable = false;
    if (AudioFileStreamGetPropertyInfo(stream, kAudioFileStreamProperty_FormatList, &listSize, &writable) == noErr && listSize > 0) {
      std::vector<AudioFormatListItem> items(listSize / sizeof(AudioFormatListItem));
      if (AudioFileStreamGetProperty(stream, kAudioFileStreamProperty_FormatList, &listSize, items.data()) == noErr) {
        UInt32 idx = 0, idxSize = sizeof idx;
        if (AudioFormatGetProperty(kAudioFormatProperty_FirstPlayableFormatFromList, listSize, items.data(), &idxSize, &idx) == noErr &&
            idx < items.size())
          asbd = items[idx].mASBD;
      }
    }
    // Same format as before (a parser restart): keep the converter.
    if (d->conv_ && asbd.mFormatID == d->in_.mFormatID && asbd.mSampleRate == d->in_.mSampleRate &&
        asbd.mChannelsPerFrame == d->in_.mChannelsPerFrame)
      return;
    if (d->conv_) {
      AudioConverterDispose(d->conv_);
      d->conv_ = nullptr;
    }
    d->in_ = asbd;
    d->outCh_ = std::max<UInt32>(1, std::min<UInt32>(2, asbd.mChannelsPerFrame));
    AudioStreamBasicDescription out{};
    out.mSampleRate = asbd.mSampleRate;
    out.mFormatID = kAudioFormatLinearPCM;
    out.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    out.mChannelsPerFrame = d->outCh_;
    out.mBitsPerChannel = 32;
    out.mBytesPerFrame = 4 * d->outCh_;
    out.mFramesPerPacket = 1;
    out.mBytesPerPacket = out.mBytesPerFrame;
    OSStatus st = AudioConverterNew(&asbd, &out, &d->conv_);
    if (st != noErr) {
      logf("decoder: AudioConverterNew failed %d (format %u)", (int)st, (unsigned)asbd.mFormatID);
      d->conv_ = nullptr;
      return;
    }
    if (asbd.mChannelsPerFrame > 2) {
      SInt32 map[2] = {0, 1};
      AudioConverterSetProperty(d->conv_, kAudioConverterChannelMap, sizeof map, map);
    }
    UInt32 cookieSize = 0;
    if (AudioFileStreamGetPropertyInfo(stream, kAudioFileStreamProperty_MagicCookieData, &cookieSize, &writable) == noErr &&
        cookieSize > 0) {
      std::vector<uint8_t> cookie(cookieSize);
      if (AudioFileStreamGetProperty(stream, kAudioFileStreamProperty_MagicCookieData, &cookieSize, cookie.data()) == noErr)
        AudioConverterSetProperty(d->conv_, kAudioConverterDecompressionMagicCookie, cookieSize, cookie.data());
    }
    d->outRate_ = (int)asbd.mSampleRate;
    switch (asbd.mFormatID) {
      case kAudioFormatMPEGLayer3: d->formatName_ = "MP3"; break;
      case kAudioFormatMPEGLayer2: d->formatName_ = "MP2"; break;
      case kAudioFormatMPEG4AAC: d->formatName_ = "AAC-LC"; break;
      case kAudioFormatMPEG4AAC_HE: d->formatName_ = "HE-AAC"; break;
      case kAudioFormatMPEG4AAC_HE_V2: d->formatName_ = "HE-AAC v2"; break;
      default: d->formatName_ = d->codec_ == Codec::MP3 ? "MP3" : "AAC"; break;
    }
    logf("decoder: %s %d Hz %u ch", d->formatName_.c_str(), d->outRate_, (unsigned)asbd.mChannelsPerFrame);
  }

  static void packetsProc(void* ud, UInt32 numBytes, UInt32 numPackets, const void* data, AudioStreamPacketDescription* descs) {
    MacDecoder* d = (MacDecoder*)ud;
    if (!d->conv_ || numPackets == 0) return;
    const uint8_t* bytes = (const uint8_t*)data;
    // keep the previously supplied packet alive (the converter may still point at it)
    if (d->packets_.size() > 1) d->packets_.erase(d->packets_.begin(), d->packets_.end() - 1);
    d->firstNew_ = d->packets_.size();
    if (descs) {
      for (UInt32 i = 0; i < numPackets; ++i) {
        const auto& pd = descs[i];
        if (pd.mStartOffset + pd.mDataByteSize > numBytes) continue;
        Packet p;
        p.bytes.assign(bytes + pd.mStartOffset, bytes + pd.mStartOffset + pd.mDataByteSize);
        d->packets_.push_back(std::move(p));
      }
    } else {
      UInt32 per = d->in_.mBytesPerPacket ? d->in_.mBytesPerPacket : numBytes / numPackets;
      for (UInt32 i = 0; i < numPackets && (i + 1) * per <= numBytes; ++i) {
        Packet p;
        p.bytes.assign(bytes + i * per, bytes + (i + 1) * per);
        d->packets_.push_back(std::move(p));
      }
    }
    d->next_ = d->firstNew_;
    d->convert();
  }

  static OSStatus inputProc(AudioConverterRef, UInt32* ioNumberDataPackets, AudioBufferList* ioData,
                            AudioStreamPacketDescription** outDesc, void* ud) {
    MacDecoder* d = (MacDecoder*)ud;
    if (d->next_ >= d->packets_.size()) {
      *ioNumberDataPackets = 0;
      return kNoMoreData;
    }
    Packet& p = d->packets_[d->next_++];
    ioData->mNumberBuffers = 1;
    ioData->mBuffers[0].mData = p.bytes.data();
    ioData->mBuffers[0].mDataByteSize = (UInt32)p.bytes.size();
    ioData->mBuffers[0].mNumberChannels = d->in_.mChannelsPerFrame;
    d->desc_.mStartOffset = 0;
    d->desc_.mVariableFramesInPacket = 0;
    d->desc_.mDataByteSize = (UInt32)p.bytes.size();
    if (outDesc) *outDesc = &d->desc_;
    *ioNumberDataPackets = 1;
    return noErr;
  }

  void convert() {
    const UInt32 maxFrames = 4096;
    pcm_.resize(maxFrames * outCh_);
    for (;;) {
      AudioBufferList abl;
      abl.mNumberBuffers = 1;
      abl.mBuffers[0].mNumberChannels = outCh_;
      abl.mBuffers[0].mDataByteSize = (UInt32)(pcm_.size() * sizeof(float));
      abl.mBuffers[0].mData = pcm_.data();
      UInt32 frames = maxFrames;
      OSStatus st = AudioConverterFillComplexBuffer(conv_, &MacDecoder::inputProc, this, &frames, &abl, nullptr);
      if (frames > 0 && out_) {
        PcmBlock b;
        b.data = pcm_.data();
        b.frames = (int)frames;
        b.channels = (int)outCh_;
        b.sampleRate = outRate_;
        (*out_)(b);
      }
      if (st == kNoMoreData) break;
      if (st != noErr) {
        logf("decoder: convert error %d, resetting", (int)st);
        AudioConverterReset(conv_);
        next_ = packets_.size();
        break;
      }
      if (frames == 0) break;
    }
  }

  Codec codec_ = Codec::Unknown;
  AudioFileStreamID stream_ = nullptr;
  AudioConverterRef conv_ = nullptr;
  AudioStreamBasicDescription in_{};
  UInt32 outCh_ = 2;
  int outRate_ = 44100;
  std::vector<Packet> packets_;
  size_t next_ = 0, firstNew_ = 0;
  AudioStreamPacketDescription desc_{};
  std::vector<float> pcm_;
  const std::function<void(const PcmBlock&)>* out_ = nullptr;
  bool discontinuity_ = false;
  int parseErrors_ = 0;
  std::string formatName_;
};

}  // namespace

std::unique_ptr<Decoder> platformCreateDecoder() { return std::unique_ptr<Decoder>(new MacDecoder()); }

// ------------------------------------------------------------------------------------------------
// Sound output: the default output AudioUnit at 48 kHz float stereo (Core Audio converts to the
// device's own rate and follows the default device when it changes).
namespace {

class MacAudioOutput : public AudioOutput {
 public:
  ~MacAudioOutput() override { stop(); }

  bool start(Render render, std::string& err) override {
    render_ = std::move(render);
    AudioComponentDescription desc{};
    desc.componentType = kAudioUnitType_Output;
    desc.componentSubType = kAudioUnitSubType_DefaultOutput;
    desc.componentManufacturer = kAudioUnitManufacturer_Apple;
    AudioComponent comp = AudioComponentFindNext(nullptr, &desc);
    if (!comp || AudioComponentInstanceNew(comp, &unit_) != noErr) {
      err = "the Mac's sound output couldn't be opened";
      return false;
    }
    AudioStreamBasicDescription f{};
    f.mSampleRate = kRate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    f.mChannelsPerFrame = 2;
    f.mBitsPerChannel = 32;
    f.mBytesPerFrame = 8;
    f.mFramesPerPacket = 1;
    f.mBytesPerPacket = 8;
    OSStatus st = AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f);
    if (st != noErr) {
      err = format("the Mac's sound output refused the format (%d)", (int)st);
      return false;
    }
    UInt32 maxFrames = 4096;
    AudioUnitSetProperty(unit_, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &maxFrames, sizeof maxFrames);
    AURenderCallbackStruct cb{&MacAudioOutput::renderProc, this};
    AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
    if ((st = AudioUnitInitialize(unit_)) != noErr) {
      err = format("the Mac's sound output couldn't start (%d)", (int)st);
      return false;
    }
    if ((st = AudioOutputUnitStart(unit_)) != noErr) {
      err = format("the Mac's sound output couldn't start (%d)", (int)st);
      return false;
    }
    running_ = true;
    return true;
  }

  void stop() override {
    if (unit_) {
      if (running_) AudioOutputUnitStop(unit_);
      AudioUnitUninitialize(unit_);
      AudioComponentInstanceDispose(unit_);
    }
    unit_ = nullptr;
    running_ = false;
  }

  int sampleRate() const override { return kRate; }

  std::string deviceName() const override {
    AudioObjectID dev = 0;
    UInt32 size = sizeof dev;
    AudioObjectPropertyAddress a{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal,
                                 kAudioObjectPropertyElementMain};
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, &dev) != noErr) return "Default output";
    CFStringRef name = nullptr;
    size = sizeof name;
    AudioObjectPropertyAddress n{kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    if (AudioObjectGetPropertyData(dev, &n, 0, nullptr, &size, &name) != noErr || !name) return "Default output";
    char buf[256];
    std::string out = CFStringGetCString(name, buf, sizeof buf, kCFStringEncodingUTF8) ? buf : "Default output";
    CFRelease(name);
    return out;
  }

 private:
  static OSStatus renderProc(void* ud, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames,
                             AudioBufferList* io) {
    MacAudioOutput* o = (MacAudioOutput*)ud;
    float* buf = (float*)io->mBuffers[0].mData;
    if (o->render_)
      o->render_(buf, (int)frames);
    else
      memset(buf, 0, frames * 8);
    return noErr;
  }
  static const int kRate = 48000;
  AudioUnit unit_ = nullptr;
  bool running_ = false;
  Render render_;
};

}  // namespace

std::unique_ptr<AudioOutput> platformCreateAudioOutput() { return std::unique_ptr<AudioOutput>(new MacAudioOutput()); }

// ---------------- AAC encoding, for recordings saved as .m4a ----------------
namespace {

const OSStatus kEncoderWantsMore = 'wdWM';

class MacAacEncoder : public AacEncoder {
 public:
  ~MacAacEncoder() override {
    if (conv_) AudioConverterDispose(conv_);
  }

  bool open(int rate, int channels, int kbps, std::string& err) override {
    channels_ = std::max(1, std::min(2, channels));
    AudioStreamBasicDescription in = {};
    in.mSampleRate = rate;
    in.mFormatID = kAudioFormatLinearPCM;
    in.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    in.mChannelsPerFrame = (UInt32)channels_;
    in.mBitsPerChannel = 32;
    in.mBytesPerFrame = 4 * (UInt32)channels_;
    in.mFramesPerPacket = 1;
    in.mBytesPerPacket = in.mBytesPerFrame;
    AudioStreamBasicDescription out = {};
    out.mSampleRate = rate;
    out.mFormatID = kAudioFormatMPEG4AAC;
    out.mFormatFlags = kMPEG4Object_AAC_LC;
    out.mChannelsPerFrame = (UInt32)channels_;
    out.mFramesPerPacket = 1024;
    OSStatus st = AudioConverterNew(&in, &out, &conv_);
    if (st != noErr) {
      err = format("the Mac's AAC encoder couldn't start (%d)", (int)st);
      return false;
    }
    UInt32 bitrate = (UInt32)kbps * 1000;
    st = AudioConverterSetProperty(conv_, kAudioConverterEncodeBitRate, sizeof bitrate, &bitrate);
    if (st != noErr) logf("recording: the AAC encoder kept its own bit rate (%d)", (int)st);
    UInt32 size = sizeof maxPacket_;
    if (AudioConverterGetProperty(conv_, kAudioConverterPropertyMaximumOutputPacketSize, &size, &maxPacket_) != noErr ||
        maxPacket_ == 0)
      maxPacket_ = 8192;
    packet_.resize(maxPacket_);
    return true;
  }

  bool encode(const float* pcm, int frames, const Out& out, std::string& err) override {
    if (frames > 0) fifo_.insert(fifo_.end(), pcm, pcm + (size_t)frames * (size_t)channels_);
    return pump(out, false, err);
  }

  bool finish(const Out& out, std::string& err) override { return pump(out, true, err); }

 private:
  // Takes packets out until the encoder has used all the samples given (or, at the end, until it is empty).
  // It only asks for more input once it used up the last; so when it stops for more, none of fifo_ is in use.
  bool pump(const Out& out, bool end, std::string& err) {
    end_ = end;
    for (int guard = 0; guard < 100000; ++guard) {
      AudioBufferList abl;
      abl.mNumberBuffers = 1;
      abl.mBuffers[0].mNumberChannels = (UInt32)channels_;
      abl.mBuffers[0].mDataByteSize = maxPacket_;
      abl.mBuffers[0].mData = packet_.data();
      UInt32 packets = 1;
      AudioStreamPacketDescription desc = {};
      OSStatus st = AudioConverterFillComplexBuffer(conv_, &MacAacEncoder::input, this, &packets, &abl, &desc);
      if (packets > 0 && abl.mBuffers[0].mDataByteSize > 0) {
        UInt32 bytes = desc.mDataByteSize ? desc.mDataByteSize : abl.mBuffers[0].mDataByteSize;
        out(packet_.data() + desc.mStartOffset, bytes);
      }
      if (st == kEncoderWantsMore) break;
      if (st != noErr) {
        err = format("the Mac's AAC encoder stopped (%d)", (int)st);
        return false;
      }
      if (packets == 0) break;  // the end: everything is out
    }
    fifo_.erase(fifo_.begin(), fifo_.begin() + (long)std::min(pos_, fifo_.size()));
    pos_ = 0;
    return true;
  }

  static OSStatus input(AudioConverterRef, UInt32* ioPackets, AudioBufferList* io, AudioStreamPacketDescription**,
                        void* user) {
    auto* self = static_cast<MacAacEncoder*>(user);
    size_t avail = (self->fifo_.size() - self->pos_) / (size_t)self->channels_;
    if (avail == 0) {
      *ioPackets = 0;
      io->mBuffers[0].mData = nullptr;
      io->mBuffers[0].mDataByteSize = 0;
      return self->end_ ? noErr : kEncoderWantsMore;  // noErr with nothing = the end of the recording
    }
    UInt32 n = (UInt32)std::min<size_t>(*ioPackets, avail);
    io->mBuffers[0].mData = self->fifo_.data() + self->pos_;
    io->mBuffers[0].mDataByteSize = n * 4 * (UInt32)self->channels_;
    io->mBuffers[0].mNumberChannels = (UInt32)self->channels_;
    *ioPackets = n;
    self->pos_ += (size_t)n * (size_t)self->channels_;
    return noErr;
  }

  AudioConverterRef conv_ = nullptr;
  int channels_ = 2;
  UInt32 maxPacket_ = 0;
  std::vector<uint8_t> packet_;
  std::vector<float> fifo_;
  size_t pos_ = 0;
  bool end_ = false;
};

}  // namespace

std::unique_ptr<AacEncoder> platformCreateAacEncoder() { return std::unique_ptr<AacEncoder>(new MacAacEncoder()); }

std::string platformMusicFolder() {
  @autoreleasepool {
    NSArray* dirs = NSSearchPathForDirectoriesInDomains(NSMusicDirectory, NSUserDomainMask, YES);
    NSString* d = dirs.count ? dirs[0] : [NSHomeDirectory() stringByAppendingPathComponent:@"Music"];
    return std::string(d.UTF8String);
  }
}

bool platformOpenFolder(const std::string& path) {
  @autoreleasepool {
    makeDirs(path);
    NSURL* u = [NSURL fileURLWithPath:@(path.c_str()) isDirectory:YES];
    return u && [[NSWorkspace sharedWorkspace] openURL:u];
  }
}

}  // namespace wd
