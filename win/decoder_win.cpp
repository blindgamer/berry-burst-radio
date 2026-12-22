// Berry Burst Radio for Windows — MP3 and AAC (ADTS) decoding with the Media Foundation decoders that come
// with Windows. Frames are found and checked here; each whole frame goes to the decoder MFT.
// mfplat.dll is loaded at run time so the app still starts on Windows "N" editions without the
// Media Feature Pack (it then says what is missing instead of failing to launch).
#include "win_common.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mmreg.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include "common.h"
#include "decoder.h"
#include "platform.h"

using namespace wdw;

namespace {

// ---- Media Foundation entry points, loaded once ----
struct MfApi {
  bool ok = false;
  std::string error;
  HRESULT(WINAPI* Startup)(ULONG, DWORD) = nullptr;
  HRESULT(WINAPI* TEnumEx)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO*, const MFT_REGISTER_TYPE_INFO*, IMFActivate***,
                           UINT32*) = nullptr;
  HRESULT(WINAPI* CreateMediaType)(IMFMediaType**) = nullptr;
  HRESULT(WINAPI* CreateSample)(IMFSample**) = nullptr;
  HRESULT(WINAPI* CreateMemoryBuffer)(DWORD, IMFMediaBuffer**) = nullptr;
  HRESULT(WINAPI* InitFromWaveFormatEx)(IMFMediaType*, const WAVEFORMATEX*, UINT32) = nullptr;
};

MfApi& mf() {
  static MfApi api;
  static std::once_flag once;
  std::call_once(once, [] {
    HMODULE m = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!m) {
      api.error =
          "Windows Media Foundation is not installed (Windows N edition?). Install the Media Feature Pack from "
          "Settings > Apps > Optional features to play stations.";
      return;
    }
    api.Startup = procAddress<decltype(api.Startup)>(m, "MFStartup");
    api.TEnumEx = procAddress<decltype(api.TEnumEx)>(m, "MFTEnumEx");
    api.CreateMediaType = procAddress<decltype(api.CreateMediaType)>(m, "MFCreateMediaType");
    api.CreateSample = procAddress<decltype(api.CreateSample)>(m, "MFCreateSample");
    api.CreateMemoryBuffer = procAddress<decltype(api.CreateMemoryBuffer)>(m, "MFCreateMemoryBuffer");
    api.InitFromWaveFormatEx = procAddress<decltype(api.InitFromWaveFormatEx)>(m, "MFInitMediaTypeFromWaveFormatEx");
    if (!api.Startup || !api.TEnumEx || !api.CreateMediaType || !api.CreateSample || !api.CreateMemoryBuffer ||
        !api.InitFromWaveFormatEx) {
      api.error = std::string("This version of Windows Media Foundation is missing functions ") + wd::kAppName + " needs.";
      return;
    }
    HRESULT hr = api.Startup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
      api.error = "Media Foundation would not start: " + hrText(hr);
      return;
    }
    api.ok = true;
  });
  return api;
}

// ---- frame headers ----
struct FrameInfo {
  int length = 0;      // whole frame in bytes, header included
  int sampleRate = 0;
  int channels = 0;
  int samples = 0;     // PCM frames per channel this frame decodes to
  int bitrate = 0;     // kbps (MP3)
  int layer = 0;       // MP3: 1, 2, 3
  int version = 0;     // MP3: 1 = MPEG-1, 2 = MPEG-2, 25 = MPEG-2.5
  int profile = 0;     // AAC: ADTS profile (0 Main, 1 LC, 2 SSR, 3 LTP)
  int sfIndex = 0;     // AAC sampling-frequency index
  int chanConfig = 0;  // AAC channel configuration
};

const int kAacRates[16] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050,
                           16000, 12000, 11025, 8000,  7350,  0,     0,     0};

bool parseAdts(const uint8_t* p, FrameInfo& f) {
  if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0) return false;  // sync, layer must be 0
  int sfi = (p[2] >> 2) & 0x0F;
  if (sfi > 12) return false;
  int frameLen = ((p[3] & 0x03) << 11) | (p[4] << 3) | (p[5] >> 5);
  bool crc = (p[1] & 0x01) == 0;
  if (frameLen < (crc ? 9 : 7) || frameLen > 8192) return false;
  f = FrameInfo();
  f.length = frameLen;
  f.profile = (p[2] >> 6) & 0x03;
  f.sfIndex = sfi;
  f.sampleRate = kAacRates[sfi];
  f.chanConfig = ((p[2] & 0x01) << 2) | ((p[3] >> 6) & 0x03);
  f.channels = f.chanConfig == 0 ? 2 : (f.chanConfig == 7 ? 8 : f.chanConfig);
  f.samples = 1024 * ((p[6] & 0x03) + 1);
  return true;
}

bool parseMpeg(const uint8_t* p, FrameInfo& f) {
  if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
  int verBits = (p[1] >> 3) & 0x03;    // 0 = 2.5, 1 = reserved, 2 = MPEG-2, 3 = MPEG-1
  int layerBits = (p[1] >> 1) & 0x03;  // 1 = III, 2 = II, 3 = I, 0 = reserved
  if (verBits == 1 || layerBits == 0) return false;
  int brIndex = (p[2] >> 4) & 0x0F;
  int srIndex = (p[2] >> 2) & 0x03;
  if (brIndex == 0 || brIndex == 15 || srIndex == 3) return false;  // free format is not supported
  int padding = (p[2] >> 1) & 0x01;
  int mode = (p[3] >> 6) & 0x03;
  static const int br[2][3][15] = {
      {// MPEG-1: layer I, II, III
       {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
       {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
       {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}},
      {// MPEG-2 / 2.5
       {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
       {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
       {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}}};
  static const int sr[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};
  int vi = verBits == 3 ? 0 : 1;
  int layer = 4 - layerBits;  // 1, 2, 3
  int kbps = br[vi][layer - 1][brIndex];
  int rate = sr[verBits == 3 ? 0 : (verBits == 2 ? 1 : 2)][srIndex];
  int len, samples;
  if (layer == 1) {
    len = (12 * kbps * 1000 / rate + padding) * 4;
    samples = 384;
  } else if (layer == 2) {
    len = 144 * kbps * 1000 / rate + padding;
    samples = 1152;
  } else {
    bool mpeg1 = verBits == 3;
    len = (mpeg1 ? 144 : 72) * kbps * 1000 / rate + padding;
    samples = mpeg1 ? 1152 : 576;
  }
  if (len < 21 || len > 8192) return false;
  f = FrameInfo();
  f.length = len;
  f.sampleRate = rate;
  f.channels = mode == 3 ? 1 : 2;
  f.samples = samples;
  f.bitrate = kbps;
  f.layer = layer;
  f.version = verBits == 3 ? 1 : (verBits == 2 ? 2 : 25);
  return true;
}

// ---- the decoder ----
class MfDecoder : public wd::Decoder {
 public:
  ~MfDecoder() override { releaseMft(); }

  bool open(wd::Codec codec, std::string& err) override {
    codec_ = codec;
    if (codec != wd::Codec::MP3 && codec != wd::Codec::AAC) {
      err = std::string(wd::kAppName) + " can only decode MP3, AAC and Ogg Vorbis streams";
      return false;
    }
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // the player thread; STA callers are fine too
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) wd::logf("Decoder: CoInitializeEx: %s", hrText(hr).c_str());
    MfApi& api = mf();
    if (!api.ok) {
      err = api.error;
      return false;
    }
    pending_.clear();
    pos_ = 0;
    locked_ = false;
    badFrames_ = 0;
    return true;
  }

  bool feed(const uint8_t* data, size_t len, const std::function<void(const wd::PcmBlock&)>& out,
            std::string& err) override {
    if (len) pending_.insert(pending_.end(), data, data + len);
    while (true) {
      size_t have = pending_.size() - pos_;
      if (have < 10) break;
      const uint8_t* p = pending_.data() + pos_;
      // ID3v2 tags (HLS segments start with one; some servers send them mid-stream).
      if (p[0] == 'I' && p[1] == 'D' && p[2] == '3' && p[3] < 0x05 && (p[6] | p[7] | p[8] | p[9]) < 0x80) {
        size_t size = ((size_t)p[6] << 21) | ((size_t)p[7] << 14) | ((size_t)p[8] << 7) | p[9];
        size_t skip = 10 + size + ((p[5] & 0x10) ? 10 : 0);
        if (skip > (4u << 20)) {
          pos_ += 3;
          continue;
        }
        if (have < skip) break;  // wait for the rest of the tag
        pos_ += skip;
        locked_ = false;
        continue;
      }
      FrameInfo fi;
      bool okHeader = codec_ == wd::Codec::AAC ? parseAdts(p, fi) : parseMpeg(p, fi);
      if (!okHeader) {
        if (locked_) {
          locked_ = false;
          ++resyncs_;
        }
        ++pos_;
        continue;
      }
      if (!locked_) {
        // Make sure this is a real frame: the next header must follow right after and match.
        if (have < (size_t)fi.length + 7) {  // an ADTS header is 7 bytes
          if (have > 64 * 1024) {
            ++pos_;
            continue;
          }
          break;
        }
        FrameInfo next;
        const uint8_t* q = p + fi.length;
        bool nextOk = codec_ == wd::Codec::AAC ? parseAdts(q, next) : parseMpeg(q, next);
        if (!nextOk || next.sampleRate != fi.sampleRate || next.layer != fi.layer ||
            (codec_ == wd::Codec::AAC && next.profile != fi.profile)) {
          ++pos_;
          continue;
        }
        locked_ = true;
      }
      if (have < (size_t)fi.length) break;
      if (!decodeFrame(p, fi, out, err)) return false;
      pos_ += fi.length;
    }
    // Drop what has been consumed; never let junk pile up.
    if (pos_ > 0) {
      pending_.erase(pending_.begin(), pending_.begin() + (std::ptrdiff_t)pos_);
      pos_ = 0;
    }
    if (pending_.size() > (8u << 20)) {
      pending_.erase(pending_.begin(), pending_.end() - 16);
      locked_ = false;
    }
    return true;
  }

  void reset() override {
    pending_.clear();
    pos_ = 0;
    locked_ = false;
    if (mft_) {
      mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
      sampleTime_ = 0;
    }
  }

  std::string formatName() const override { return formatName_; }

 private:
  bool decodeFrame(const uint8_t* p, const FrameInfo& fi, const std::function<void(const wd::PcmBlock&)>& out,
                   std::string& err) {
    if (!mft_ || fi.sampleRate != inRate_ || fi.channels != inChannels_ || fi.layer != inLayer_) {
      if (mft_) drain(out);  // keep what the old setup still holds
      std::string why;
      if (!createMft(fi, why)) {
        // A frame the decoders refuse (odd rate, Layer I/II without a decoder): skip it, give up if all do.
        if (++badFrames_ > 200) {
          err = why.empty() ? "The decoder refused this stream" : why;
          return false;
        }
        return true;
      }
    }
    ComPtr<IMFMediaBuffer> buf;
    HRESULT hr = mf().CreateMemoryBuffer((DWORD)fi.length, &buf);
    if (FAILED(hr)) {
      err = "Out of memory for audio (" + hrText(hr) + ")";
      return false;
    }
    BYTE* dst = nullptr;
    if (FAILED(buf->Lock(&dst, nullptr, nullptr))) return true;
    memcpy(dst, p, (size_t)fi.length);
    buf->Unlock();
    buf->SetCurrentLength((DWORD)fi.length);
    ComPtr<IMFSample> sample;
    if (FAILED(mf().CreateSample(&sample))) return true;
    sample->AddBuffer(buf.Get());
    LONGLONG dur = (LONGLONG)fi.samples * 10000000LL / (fi.sampleRate ? fi.sampleRate : 44100);
    sample->SetSampleTime(sampleTime_);
    sample->SetSampleDuration(dur);
    sampleTime_ += dur;

    hr = mft_->ProcessInput(0, sample.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
      drain(out);
      hr = mft_->ProcessInput(0, sample.Get(), 0);
    }
    if (FAILED(hr)) {
      if (++badFrames_ % 50 == 1) wd::logf("Decoder: frame refused: %s", hrText(hr).c_str());
      if (badFrames_ > 500) {
        err = "The decoder keeps refusing this stream (" + hrText(hr) + ")";
        return false;
      }
      return true;
    }
    return drain(out);
  }

  // Pulls every decoded block out of the MFT.
  bool drain(const std::function<void(const wd::PcmBlock&)>& out) {
    for (int guard = 0; guard < 64; ++guard) {
      MFT_OUTPUT_STREAM_INFO si{};
      if (FAILED(mft_->GetOutputStreamInfo(0, &si))) return true;
      bool provides = (si.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
      ComPtr<IMFSample> mine;
      if (!provides) {
        ComPtr<IMFMediaBuffer> ob;
        DWORD size = std::max<DWORD>(si.cbSize, 256u * 1024u);
        if (FAILED(mf().CreateMemoryBuffer(size, &ob)) || FAILED(mf().CreateSample(&mine))) return true;
        mine->AddBuffer(ob.Get());
      }
      MFT_OUTPUT_DATA_BUFFER od{};
      od.dwStreamID = 0;
      od.pSample = mine.Get();
      DWORD status = 0;
      HRESULT hr = mft_->ProcessOutput(0, 1, &od, &status);
      if (od.pEvents) {
        od.pEvents->Release();
        od.pEvents = nullptr;
      }
      if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
        if (provides && od.pSample) od.pSample->Release();
        return true;
      }
      if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
        if (provides && od.pSample) od.pSample->Release();
        std::string why;
        if (!chooseOutputType(why)) {
          wd::logf("Decoder: output format change failed: %s", why.c_str());
          return true;
        }
        continue;
      }
      if (FAILED(hr)) {
        if (provides && od.pSample) od.pSample->Release();
        wd::logf("Decoder: ProcessOutput: %s", hrText(hr).c_str());
        return true;
      }
      IMFSample* s = od.pSample;
      if (s) {
        deliver(s, out);
        if (provides) s->Release();
      }
    }
    return true;
  }

  void deliver(IMFSample* s, const std::function<void(const wd::PcmBlock&)>& out) {
    ComPtr<IMFMediaBuffer> b;
    if (FAILED(s->ConvertToContiguousBuffer(&b))) return;
    BYTE* data = nullptr;
    DWORD len = 0;
    if (FAILED(b->Lock(&data, nullptr, &len))) return;
    int bytesPer = outBits_ / 8;
    int frameBytes = bytesPer * outChannels_;
    int frames = frameBytes > 0 ? (int)(len / (DWORD)frameBytes) : 0;
    if (frames > 0) {
      int outCh = outChannels_ >= 2 ? 2 : 1;
      pcm_.resize((size_t)frames * (size_t)outCh);
      for (int i = 0; i < frames; ++i) {
        const BYTE* fr = data + (size_t)i * (size_t)frameBytes;
        float c[8] = {0};
        int nch = outChannels_ > 8 ? 8 : outChannels_;
        for (int ch = 0; ch < nch; ++ch) c[ch] = sampleAt(fr + ch * bytesPer);
        if (outChannels_ == 1) {
          pcm_[(size_t)i] = c[0];
        } else if (outChannels_ == 2) {
          pcm_[(size_t)i * 2] = c[0];
          pcm_[(size_t)i * 2 + 1] = c[1];
        } else {
          // FL FR FC LFE BL BR (SL SR): fold to stereo without clipping.
          float l = c[0] + 0.707f * c[2] + 0.707f * c[4] + 0.5f * c[6];
          float r = c[1] + 0.707f * c[2] + 0.707f * c[5] + 0.5f * c[7];
          pcm_[(size_t)i * 2] = l * 0.45f;
          pcm_[(size_t)i * 2 + 1] = r * 0.45f;
        }
      }
      wd::PcmBlock blk;
      blk.data = pcm_.data();
      blk.frames = frames;
      blk.channels = outCh;
      blk.sampleRate = outRate_;
      out(blk);
    }
    b->Unlock();
  }

  float sampleAt(const BYTE* p) const {
    if (outFloat_) {
      float f;
      memcpy(&f, p, 4);
      return f;
    }
    switch (outBits_) {
      case 16: {
        int16_t v;
        memcpy(&v, p, 2);
        return v / 32768.0f;
      }
      case 24: {
        int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24);
        return (float)(v / 2147483648.0);
      }
      case 32: {
        int32_t v;
        memcpy(&v, p, 4);
        return (float)(v / 2147483648.0);
      }
      case 8:
        return (p[0] - 128) / 128.0f;
    }
    return 0.0f;
  }

  bool createMft(const FrameInfo& fi, std::string& why) {
    releaseMft();
    MfApi& api = mf();
    if (!api.ok) {
      why = api.error;
      return false;
    }
    GUID subtype = codec_ == wd::Codec::AAC ? MFAudioFormat_AAC : (fi.layer == 3 ? MFAudioFormat_MP3 : MFAudioFormat_MPEG);
    MFT_REGISTER_TYPE_INFO in{MFMediaType_Audio, subtype};
    IMFActivate** acts = nullptr;
    UINT32 n = 0;
    HRESULT hr = api.TEnumEx(MFT_CATEGORY_AUDIO_DECODER,
                             MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER, &in,
                             nullptr, &acts, &n);
    if (FAILED(hr) || n == 0) {
      why = std::string("Windows has no ") + (codec_ == wd::Codec::AAC ? "AAC" : (fi.layer == 3 ? "MP3" : "MPEG audio")) +
            " decoder installed" + (FAILED(hr) ? " (" + hrText(hr) + ")" : "");
      if (acts) CoTaskMemFree(acts);
      logOnce(why);
      return false;
    }
    for (UINT32 i = 0; i < n; ++i) {
      if (!mft_) {
        ComPtr<IMFTransform> t;
        if (SUCCEEDED(acts[i]->ActivateObject(IID_PPV_ARGS(&t)))) {
          if (setInputType(t.Get(), fi, why)) mft_ = t;
          else acts[i]->ShutdownObject();
        }
      }
      acts[i]->Release();
    }
    CoTaskMemFree(acts);
    if (!mft_) {
      logOnce("Decoder: no decoder accepted the stream: " + why);
      return false;
    }
    if (!chooseOutputType(why)) {
      releaseMft();
      logOnce("Decoder: " + why);
      return false;
    }
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    inRate_ = fi.sampleRate;
    inChannels_ = fi.channels;
    inLayer_ = fi.layer;
    sampleTime_ = 0;
    if (codec_ == wd::Codec::MP3) {
      formatName_ = fi.layer == 3 ? "MP3" : (fi.layer == 2 ? "MP2" : "MP1");
    } else {
      formatName_ = fi.profile == 1 ? "AAC-LC" : "AAC";
      updateAacName();
    }
    wd::logf("Decoder: %s %d Hz %d ch -> %d Hz %d ch %s%d", formatName_.c_str(), fi.sampleRate, fi.channels, outRate_,
             outChannels_, outFloat_ ? "float" : "pcm", outBits_);
    return true;
  }

  bool setInputType(IMFTransform* t, const FrameInfo& fi, std::string& why) {
    MfApi& api = mf();
    if (codec_ == wd::Codec::MP3) {
      ComPtr<IMFMediaType> mt;
      if (FAILED(api.CreateMediaType(&mt))) return false;
      HRESULT hr;
      if (fi.layer == 3) {
        MPEGLAYER3WAVEFORMAT wf{};
        wf.wfx.wFormatTag = WAVE_FORMAT_MPEGLAYER3;
        wf.wfx.nChannels = (WORD)fi.channels;
        wf.wfx.nSamplesPerSec = (DWORD)fi.sampleRate;
        wf.wfx.nAvgBytesPerSec = (DWORD)(fi.bitrate * 1000 / 8);
        wf.wfx.nBlockAlign = 1;
        wf.wfx.wBitsPerSample = 0;
        wf.wfx.cbSize = MPEGLAYER3_WFX_EXTRA_BYTES;
        wf.wID = MPEGLAYER3_ID_MPEG;
        wf.fdwFlags = MPEGLAYER3_FLAG_PADDING_OFF;
        wf.nBlockSize = (WORD)fi.length;
        wf.nFramesPerBlock = 1;
        wf.nCodecDelay = 1393;
        hr = api.InitFromWaveFormatEx(mt.Get(), &wf.wfx, sizeof wf);
      } else {
        MPEG1WAVEFORMAT wf{};
        wf.wfx.wFormatTag = WAVE_FORMAT_MPEG;
        wf.wfx.nChannels = (WORD)fi.channels;
        wf.wfx.nSamplesPerSec = (DWORD)fi.sampleRate;
        wf.wfx.nAvgBytesPerSec = (DWORD)(fi.bitrate * 1000 / 8);
        wf.wfx.nBlockAlign = (WORD)fi.length;
        wf.wfx.wBitsPerSample = 0;
        wf.wfx.cbSize = sizeof(MPEG1WAVEFORMAT) - sizeof(WAVEFORMATEX);
        wf.fwHeadLayer = fi.layer == 2 ? ACM_MPEG_LAYER2 : ACM_MPEG_LAYER1;
        wf.dwHeadBitrate = (DWORD)fi.bitrate * 1000;
        wf.fwHeadMode = fi.channels == 1 ? ACM_MPEG_SINGLECHANNEL : ACM_MPEG_STEREO;
        wf.fwHeadModeExt = 0;
        wf.wHeadEmphasis = 1;
        wf.fwHeadFlags = fi.version == 1 ? ACM_MPEG_ID_MPEG1 : 0;
        hr = api.InitFromWaveFormatEx(mt.Get(), &wf.wfx, sizeof wf);
      }
      if (FAILED(hr)) {
        why = "Could not describe the MP3 format: " + hrText(hr);
        return false;
      }
      hr = t->SetInputType(0, mt.Get(), 0);
      if (FAILED(hr)) why = "The MP3 decoder refused the format: " + hrText(hr);
      return SUCCEEDED(hr);
    }
    // AAC in ADTS frames. MF_MT_USER_DATA = the HEAACWAVEINFO part after WAVEFORMATEX (12 bytes),
    // optionally followed by the AudioSpecificConfig. Try both, and with/without bits-per-sample.
    for (int attempt = 0; attempt < 4; ++attempt) {
      ComPtr<IMFMediaType> mt;
      if (FAILED(api.CreateMediaType(&mt))) return false;
      mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
      mt->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
      mt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)fi.sampleRate);
      mt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)fi.channels);
      if (attempt < 2) mt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
      mt->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 1);
      mt->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0xFE);
      uint8_t ud[14] = {0};
      ud[0] = 1;     // wPayloadType = ADTS
      ud[2] = 0xFE;  // wAudioProfileLevelIndication = unspecified
      UINT32 udLen = 12;
      if (attempt % 2 == 1) {
        int aot = fi.profile + 1;
        ud[12] = (uint8_t)((aot << 3) | (fi.sfIndex >> 1));
        ud[13] = (uint8_t)(((fi.sfIndex & 1) << 7) | ((fi.chanConfig & 0x0F) << 3));
        udLen = 14;
      }
      mt->SetBlob(MF_MT_USER_DATA, ud, udLen);
      HRESULT hr = t->SetInputType(0, mt.Get(), 0);
      if (SUCCEEDED(hr)) return true;
      why = "The AAC decoder refused the format (" + std::to_string(fi.sampleRate) + " Hz, " +
            std::to_string(fi.channels) + " channels): " + hrText(hr);
    }
    return false;
  }

  bool chooseOutputType(std::string& why) {
    ComPtr<IMFMediaType> best;
    int bestScore = -1;
    for (DWORD i = 0;; ++i) {
      ComPtr<IMFMediaType> t;
      HRESULT hr = mft_->GetOutputAvailableType(0, i, &t);
      if (hr == MF_E_NO_MORE_TYPES || FAILED(hr)) break;
      GUID sub{};
      t->GetGUID(MF_MT_SUBTYPE, &sub);
      UINT32 bits = 0;
      t->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
      int score = -1;
      if (sub == MFAudioFormat_Float && bits == 32) score = 3;
      else if (sub == MFAudioFormat_PCM && bits == 16) score = 2;
      else if (sub == MFAudioFormat_PCM && (bits == 24 || bits == 32)) score = 1;
      if (score > bestScore) {
        bestScore = score;
        best = t;
      }
    }
    if (!best) {
      why = "the decoder offers no usable output format";
      return false;
    }
    HRESULT hr = mft_->SetOutputType(0, best.Get(), 0);
    if (FAILED(hr)) {
      why = "the decoder refused its own output format: " + hrText(hr);
      return false;
    }
    GUID sub{};
    best->GetGUID(MF_MT_SUBTYPE, &sub);
    UINT32 v = 0;
    outFloat_ = sub == MFAudioFormat_Float;
    outBits_ = SUCCEEDED(best->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &v)) && v ? (int)v : (outFloat_ ? 32 : 16);
    outRate_ = SUCCEEDED(best->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v)) && v ? (int)v : inRate_;
    outChannels_ = SUCCEEDED(best->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v)) && v ? (int)v : 2;
    if (codec_ == wd::Codec::AAC) updateAacName();
    return true;
  }

  void updateAacName() {
    if (inRate_ <= 0 || outRate_ <= 0) return;
    if (outRate_ >= inRate_ * 2 - 100) formatName_ = (inChannels_ == 1 && outChannels_ >= 2) ? "HE-AAC v2" : "HE-AAC";
  }

  void releaseMft() {
    if (mft_) {
      mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
      mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
      mft_.Reset();
    }
  }

  void logOnce(const std::string& s) {
    if (s == lastLog_) return;
    lastLog_ = s;
    wd::logf("%s", s.c_str());
  }

  wd::Codec codec_ = wd::Codec::Unknown;
  ComPtr<IMFTransform> mft_;
  std::vector<uint8_t> pending_;
  size_t pos_ = 0;
  bool locked_ = false;
  int resyncs_ = 0;
  int badFrames_ = 0;
  int inRate_ = 0, inChannels_ = 0, inLayer_ = 0;
  int outRate_ = 0, outChannels_ = 2, outBits_ = 16;
  bool outFloat_ = false;
  LONGLONG sampleTime_ = 0;
  std::vector<float> pcm_;
  std::string formatName_;
  std::string lastLog_;
};

// ---- AAC encoding, for recordings saved as .m4a: the AAC encoder that comes with Windows (Media Foundation) ----
// It takes 16-bit sound at 44.1 or 48 kHz and gives one raw AAC-LC frame per output sample; the .m4a file around
// the frames is written by core/recorder.cpp. Made, used and released on the recording's own thread.
class MfAacEncoder : public wd::AacEncoder {
 public:
  ~MfAacEncoder() override {
    if (mft_) mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
    mft_.Reset();
    if (activate_) activate_->ShutdownObject();
    activate_.Reset();
    if (comInit_ && GetCurrentThreadId() == thread_) CoUninitialize();
  }

  bool open(int rate, int channels, int kbps, std::string& err) override {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    comInit_ = SUCCEEDED(hr);  // S_OK or S_FALSE; RPC_E_CHANGED_MODE means this thread is already set up
    thread_ = GetCurrentThreadId();
    MfApi& api = mf();
    if (!api.ok) {
      err = api.error;
      return false;
    }
    rate_ = rate;
    channels_ = channels == 1 ? 1 : 2;
    MFT_REGISTER_TYPE_INFO in{MFMediaType_Audio, MFAudioFormat_PCM};
    MFT_REGISTER_TYPE_INFO out{MFMediaType_Audio, MFAudioFormat_AAC};
    IMFActivate** acts = nullptr;
    UINT32 n = 0;
    hr = api.TEnumEx(MFT_CATEGORY_AUDIO_ENCODER,
                     MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER, &in, &out, &acts, &n);
    if (FAILED(hr) || n == 0) {
      if (acts) CoTaskMemFree(acts);
      err = "Windows has no AAC encoder installed" + (FAILED(hr) ? " (" + hrText(hr) + ")" : std::string()) +
            "; choose FLAC or WAV in Settings, Recording";
      return false;
    }
    std::string why;
    for (UINT32 i = 0; i < n; ++i) {
      if (!mft_) {
        ComPtr<IMFTransform> t;
        if (SUCCEEDED(acts[i]->ActivateObject(IID_PPV_ARGS(&t)))) {
          if (setTypes(t.Get(), kbps, why)) {
            mft_ = t;
            activate_ = acts[i];
          } else {
            acts[i]->ShutdownObject();
          }
        }
      }
      acts[i]->Release();
    }
    CoTaskMemFree(acts);
    if (!mft_) {
      err = "Windows' AAC encoder wouldn't take this sound (" + why + "); choose FLAC or WAV in Settings, Recording";
      return false;
    }
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return true;
  }

  bool encode(const float* pcm, int frames, const Out& out, std::string& err) override {
    if (!mft_ || frames <= 0) return true;
    size_t count = (size_t)frames * (size_t)channels_;
    DWORD bytes = (DWORD)(count * 2);
    ComPtr<IMFMediaBuffer> buf;
    ComPtr<IMFSample> sample;
    BYTE* dst = nullptr;
    if (FAILED(mf().CreateMemoryBuffer(bytes, &buf)) || FAILED(buf->Lock(&dst, nullptr, nullptr))) {
      err = "out of memory for the recording";
      return false;
    }
    int16_t* d = reinterpret_cast<int16_t*>(dst);
    for (size_t i = 0; i < count; ++i) {
      float v = pcm[i] * 32767.0f;
      v = v > 32767.0f ? 32767.0f : (v < -32768.0f ? -32768.0f : v);
      d[i] = (int16_t)lrintf(v);
    }
    buf->Unlock();
    buf->SetCurrentLength(bytes);
    if (FAILED(mf().CreateSample(&sample))) {
      err = "out of memory for the recording";
      return false;
    }
    sample->AddBuffer(buf.Get());
    LONGLONG start = (LONGLONG)(framesIn_ * 10000000LL / rate_);
    framesIn_ += frames;
    LONGLONG end = (LONGLONG)(framesIn_ * 10000000LL / rate_);
    sample->SetSampleTime(start);
    sample->SetSampleDuration(end - start);
    HRESULT hr = mft_->ProcessInput(0, sample.Get(), 0);
    if (hr == MF_E_NOTACCEPTING) {
      if (!drain(out, err)) return false;
      hr = mft_->ProcessInput(0, sample.Get(), 0);
    }
    if (FAILED(hr)) {
      err = "Windows' AAC encoder stopped (" + hrText(hr) + ")";
      return false;
    }
    return drain(out, err);
  }

  bool finish(const Out& out, std::string& err) override {
    if (!mft_) return true;
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    mft_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    return drain(out, err);
  }

 private:
  bool setTypes(IMFTransform* t, int kbps, std::string& why) {
    ComPtr<IMFMediaType> out, in;
    if (FAILED(mf().CreateMediaType(&out)) || FAILED(mf().CreateMediaType(&in))) {
      why = "out of memory";
      return false;
    }
    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    out->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    out->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)rate_);
    out->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)channels_);
    out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32)(kbps * 1000 / 8));  // 12000, 16000, 20000 or 24000
    out->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);                                    // raw frames
    out->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);               // AAC-LC
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)rate_);
    in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, (UINT32)channels_);
    in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, (UINT32)(2 * channels_));
    in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32)(2 * channels_ * rate_));
    in->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    // The encoder wants the output type first; try the other order too, in case a version differs.
    HRESULT hr = t->SetOutputType(0, out.Get(), 0);
    if (SUCCEEDED(hr)) hr = t->SetInputType(0, in.Get(), 0);
    if (FAILED(hr)) {
      hr = t->SetInputType(0, in.Get(), 0);
      if (SUCCEEDED(hr)) hr = t->SetOutputType(0, out.Get(), 0);
    }
    if (FAILED(hr)) why = hrText(hr);
    return SUCCEEDED(hr);
  }

  // Takes out every finished AAC frame.
  bool drain(const Out& out, std::string& err) {
    for (int guard = 0; guard < 100000; ++guard) {
      MFT_OUTPUT_STREAM_INFO si{};
      if (FAILED(mft_->GetOutputStreamInfo(0, &si))) return true;
      bool provides = (si.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
      ComPtr<IMFSample> mine;
      if (!provides) {
        ComPtr<IMFMediaBuffer> ob;
        DWORD size = std::max<DWORD>(si.cbSize, 8192u);
        if (FAILED(mf().CreateMemoryBuffer(size, &ob)) || FAILED(mf().CreateSample(&mine))) {
          err = "out of memory for the recording";
          return false;
        }
        mine->AddBuffer(ob.Get());
      }
      MFT_OUTPUT_DATA_BUFFER od{};
      od.dwStreamID = 0;
      od.pSample = mine.Get();
      DWORD status = 0;
      HRESULT hr = mft_->ProcessOutput(0, 1, &od, &status);
      if (od.pEvents) od.pEvents->Release();
      if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
        if (provides && od.pSample) od.pSample->Release();
        return true;
      }
      if (FAILED(hr)) {
        if (provides && od.pSample) od.pSample->Release();
        err = "Windows' AAC encoder stopped (" + hrText(hr) + ")";
        return false;
      }
      if (IMFSample* s = od.pSample) {
        ComPtr<IMFMediaBuffer> b;
        BYTE* data = nullptr;
        DWORD len = 0;
        if (SUCCEEDED(s->ConvertToContiguousBuffer(&b)) && SUCCEEDED(b->Lock(&data, nullptr, &len))) {
          if (len > 0) out(data, len);
          b->Unlock();
        }
        if (provides) s->Release();
      }
    }
    return true;
  }

  ComPtr<IMFTransform> mft_;
  ComPtr<IMFActivate> activate_;
  bool comInit_ = false;
  DWORD thread_ = 0;
  int rate_ = 48000, channels_ = 2;
  int64_t framesIn_ = 0;
};

}  // namespace

namespace wd {
std::unique_ptr<Decoder> platformCreateDecoder() { return std::unique_ptr<Decoder>(new MfDecoder()); }
}  // namespace wd
namespace wd {
std::unique_ptr<AacEncoder> platformCreateAacEncoder() { return std::unique_ptr<AacEncoder>(new MfAacEncoder()); }
}  // namespace wd
