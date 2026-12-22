// Berry Burst Radio for Windows — audio output through WASAPI shared mode on the default device.
//
// The player always gets one fixed rate: sampleRate() never changes after start(). Normally that is
// 48000 Hz float stereo and Windows converts to the device (AUTOCONVERTPCM). If Windows refuses that,
// the device's own mix format is used and, when a later device runs at another rate, this file
// resamples internally. Device switches (headphones plugged in, default device changed, device
// removed) reopen the new default device on the render thread without the player noticing.
#include "win_common.h"

#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

#include "audio_out.h"
#include "common.h"
#include "platform.h"

using namespace wdw;

namespace {

const GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const GUID kSubtypePcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
const int kPreferredRate = 48000;
const REFERENCE_TIME kBufferHns = 400000;  // 40 ms

class DeviceNotifier : public IMMNotificationClient {
 public:
  explicit DeviceNotifier(HANDLE reopenEvent) : event_(reopenEvent) {}
  virtual ~DeviceNotifier() {}
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
  ULONG STDMETHODCALLTYPE Release() override {
    ULONG r = --refs_;
    if (r == 0) delete this;
    return r;
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
      *ppv = static_cast<IMMNotificationClient*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
    if (flow == eRender && role == eConsole) SetEvent(event_);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }

 private:
  std::atomic<ULONG> refs_{1};
  HANDLE event_;
};

enum class SampleKind { Float32, Int16, Int24, Int32 };

class WasapiOutput : public wd::AudioOutput {
 public:
  WasapiOutput() {
    audioEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    reopenEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }
  ~WasapiOutput() override {
    stop();
    if (audioEvent_) CloseHandle(audioEvent_);
    if (stopEvent_) CloseHandle(stopEvent_);
    if (reopenEvent_) CloseHandle(reopenEvent_);
  }

  bool start(Render render, std::string& err) override {
    if (thread_.joinable()) {
      err = "Audio output already started";
      return false;
    }
    if (!audioEvent_ || !stopEvent_ || !reopenEvent_) {
      err = "Could not create audio events";
      return false;
    }
    render_ = std::move(render);
    ResetEvent(stopEvent_);
    {
      std::lock_guard<std::mutex> lk(m_);
      startDone_ = false;
      startOk_ = false;
      startErr_.clear();
    }
    thread_ = std::thread([this] { threadMain(); });
    std::unique_lock<std::mutex> lk(m_);
    if (!cv_.wait_for(lk, std::chrono::seconds(10), [this] { return startDone_; })) {
      err = "The audio device did not respond";
      lk.unlock();
      stop();
      return false;
    }
    if (!startOk_) {
      err = startErr_;
      lk.unlock();
      stop();
      return false;
    }
    return true;
  }

  void stop() override {
    if (!thread_.joinable()) return;
    SetEvent(stopEvent_);
    thread_.join();
  }

  int sampleRate() const override { return rate_.load(); }

  std::string deviceName() const override {
    std::lock_guard<std::mutex> lk(m_);
    return deviceName_;
  }

 private:
  void threadMain() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool com = SUCCEEDED(hr);
    DWORD taskIndex = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
    DeviceNotifier* notifier = nullptr;
    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator_));
    if (SUCCEEDED(hr)) {
      notifier = new DeviceNotifier(reopenEvent_);
      if (FAILED(enumerator_->RegisterEndpointNotificationCallback(notifier))) {
        notifier->Release();
        notifier = nullptr;
      }
    }
    bool first = true;
    while (true) {
      std::string err;
      bool ok = enumerator_ && openDevice(err);
      if (!enumerator_) err = "Windows audio is not available: " + hrText(hr);
      if (first) {
        first = false;
        {
          std::lock_guard<std::mutex> lk(m_);
          startDone_ = true;
          startOk_ = ok;
          startErr_ = err;
        }
        cv_.notify_all();
        if (!ok) break;
      }
      if (!ok) {
        wd::logf("Audio: could not reopen the output device: %s", err.c_str());
        if (WaitForSingleObject(stopEvent_, 1000) == WAIT_OBJECT_0) break;
        continue;
      }
      int why = runLoop();  // 0 stop, 1 reopen now, 2 device lost
      closeDevice();
      if (why == 0) break;
      if (why == 2 && WaitForSingleObject(stopEvent_, 300) == WAIT_OBJECT_0) break;
    }
    closeDevice();
    if (enumerator_ && notifier) enumerator_->UnregisterEndpointNotificationCallback(notifier);
    if (notifier) notifier->Release();
    enumerator_.Reset();
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    if (com) CoUninitialize();
  }

  bool openDevice(std::string& err) {
    HRESULT hr = enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &device_);
    if (FAILED(hr)) {
      err = hr == E_NOTFOUND ? "No speakers or headphones are connected" : "No audio output device: " + hrText(hr);
      return false;
    }
    std::string name = "Default output";
    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(device_->OpenPropertyStore(STGM_READ, &props))) {
      PROPVARIANT pv;
      PropVariantInit(&pv);
      if (SUCCEEDED(props->GetValue(kFriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) name = u8(pv.pwszVal);
      PropVariantClear(&pv);
    }
    {
      std::lock_guard<std::mutex> lk(m_);
      deviceName_ = name;
    }
    hr = device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                           reinterpret_cast<void**>(client_.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
      err = "Could not open " + name + ": " + hrText(hr);
      return false;
    }
    WAVEFORMATEX* mix = nullptr;
    hr = client_->GetMixFormat(&mix);
    if (FAILED(hr) || !mix) {
      err = "Could not read the format of " + name + ": " + hrText(hr);
      return false;
    }
    int want = rate_.load() > 0 ? rate_.load() : kPreferredRate;
    WAVEFORMATEXTENSIBLE fmt{};
    fmt.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    fmt.Format.nChannels = 2;
    fmt.Format.nSamplesPerSec = (DWORD)want;
    fmt.Format.wBitsPerSample = 32;
    fmt.Format.nBlockAlign = 8;
    fmt.Format.nAvgBytesPerSec = (DWORD)want * 8;
    fmt.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    fmt.Samples.wValidBitsPerSample = 32;
    fmt.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    fmt.SubFormat = kSubtypeFloat;
    hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED,
                             AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                 AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                             kBufferHns, 0, &fmt.Format, nullptr);
    if (SUCCEEDED(hr)) {
      devRate_ = want;
      devChannels_ = 2;
      devKind_ = SampleKind::Float32;
      devBytes_ = 4;
      if (rate_.load() == 0) rate_ = want;
    } else {
      wd::logf("Audio: 48 kHz float with conversion refused (%s); using the device format", hrText(hr).c_str());
      // Initialize can only be tried once per client: start over with the device's own format.
      client_.Reset();
      hr = device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                             reinterpret_cast<void**>(client_.GetAddressOf()));
      if (SUCCEEDED(hr))
        hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, kBufferHns, 0, mix,
                                 nullptr);
      if (FAILED(hr)) {
        CoTaskMemFree(mix);
        err = "Could not start " + name + ": " + hrText(hr);
        return false;
      }
      if (!describe(mix)) {
        CoTaskMemFree(mix);
        err = name + " uses an audio format " + wd::kAppName + " does not support";
        return false;
      }
      if (rate_.load() == 0) rate_ = devRate_;
    }
    CoTaskMemFree(mix);
    hr = client_->SetEventHandle(audioEvent_);
    if (SUCCEEDED(hr)) hr = client_->GetBufferSize(&bufferFrames_);
    if (SUCCEEDED(hr)) hr = client_->GetService(IID_PPV_ARGS(&renderClient_));
    if (FAILED(hr)) {
      err = "Could not prepare " + name + ": " + hrText(hr);
      return false;
    }
    // Scratch space for one buffer of the player's audio (plus resampling headroom).
    size_t need = ((size_t)bufferFrames_ * 2 + 1024) * 2;
    if (scratch_.size() < need) scratch_.assign(need, 0.0f);
    if (srcBuf_.size() != 512) srcBuf_.assign(512, 0.0f);  // 256 stereo frames for the resampler
    resFrac_ = 0.0;
    srcHave_ = srcPos_ = 0;
    prevL_ = prevR_ = nextL_ = nextR_ = 0.0f;
    primed_ = false;
    BYTE* data = nullptr;
    if (SUCCEEDED(renderClient_->GetBuffer(bufferFrames_, &data)))
      renderClient_->ReleaseBuffer(bufferFrames_, AUDCLNT_BUFFERFLAGS_SILENT);
    hr = client_->Start();
    if (FAILED(hr)) {
      err = "Could not start " + name + ": " + hrText(hr);
      return false;
    }
    wd::logf("Audio: %s, device %d Hz %d ch, player %d Hz", name.c_str(), devRate_, devChannels_, rate_.load());
    return true;
  }

  bool describe(const WAVEFORMATEX* wf) {
    devRate_ = (int)wf->nSamplesPerSec;
    devChannels_ = wf->nChannels;
    int bits = wf->wBitsPerSample;
    bool isFloat = wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    bool isPcm = wf->wFormatTag == WAVE_FORMAT_PCM;
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22) {
      auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf);
      isFloat = ext->SubFormat == kSubtypeFloat;
      isPcm = ext->SubFormat == kSubtypePcm;
    }
    devBytes_ = bits / 8;
    if (isFloat && bits == 32) devKind_ = SampleKind::Float32;
    else if (isPcm && bits == 16) devKind_ = SampleKind::Int16;
    else if (isPcm && bits == 24) devKind_ = SampleKind::Int24;
    else if (isPcm && bits == 32) devKind_ = SampleKind::Int32;
    else return false;
    return devChannels_ >= 1 && devRate_ > 0;
  }

  void closeDevice() {
    if (client_) client_->Stop();
    renderClient_.Reset();
    client_.Reset();
    device_.Reset();
  }

  // 0 = stop requested, 1 = reopen (default device changed / stalled), 2 = device lost
  int runLoop() {
    HANDLE waits[3] = {audioEvent_, stopEvent_, reopenEvent_};
    while (true) {
      DWORD w = WaitForMultipleObjects(3, waits, FALSE, 2000);
      if (w == WAIT_OBJECT_0 + 1) return 0;
      if (w == WAIT_OBJECT_0 + 2) {
        wd::logf("Audio: default output device changed");
        return 1;
      }
      if (w == WAIT_TIMEOUT) {
        wd::logf("Audio: the output device stopped asking for audio; reopening");
        return 1;
      }
      if (w != WAIT_OBJECT_0) return 2;
      UINT32 padding = 0;
      HRESULT hr = client_->GetCurrentPadding(&padding);
      if (FAILED(hr)) {
        wd::logf("Audio: device lost (%s)", hrText(hr).c_str());
        return 2;
      }
      UINT32 avail = bufferFrames_ > padding ? bufferFrames_ - padding : 0;
      if (avail == 0) continue;
      BYTE* data = nullptr;
      hr = renderClient_->GetBuffer(avail, &data);
      if (FAILED(hr)) {
        wd::logf("Audio: GetBuffer failed (%s)", hrText(hr).c_str());
        return 2;
      }
      fill(data, (int)avail);
      renderClient_->ReleaseBuffer(avail, 0);
    }
  }

  // Produces `frames` device frames.
  void fill(BYTE* data, int frames) {
    bool direct = devKind_ == SampleKind::Float32 && devChannels_ == 2 && devRate_ == rate_.load();
    if (direct) {
      render_(reinterpret_cast<float*>(data), frames);
      return;
    }
    float* st = scratch_.data();  // stereo frames at the device rate
    if (devRate_ == rate_.load()) {
      render_(st, frames);
    } else {
      resample(st, frames);
    }
    for (int i = 0; i < frames; ++i) {
      float l = st[i * 2], r = st[i * 2 + 1];
      BYTE* fr = data + (size_t)i * (size_t)devChannels_ * (size_t)devBytes_;
      for (int ch = 0; ch < devChannels_; ++ch) {
        float v = devChannels_ == 1 ? 0.5f * (l + r) : (ch == 0 ? l : (ch == 1 ? r : 0.0f));
        store(fr + ch * devBytes_, v);
      }
    }
  }

  void store(BYTE* p, float v) const {
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    switch (devKind_) {
      case SampleKind::Float32:
        memcpy(p, &v, 4);
        break;
      case SampleKind::Int16: {
        int16_t s = (int16_t)(v * 32767.0f);
        memcpy(p, &s, 2);
        break;
      }
      case SampleKind::Int24: {
        int32_t s = (int32_t)(v * 8388607.0f);
        p[0] = (BYTE)(s & 0xFF);
        p[1] = (BYTE)((s >> 8) & 0xFF);
        p[2] = (BYTE)((s >> 16) & 0xFF);
        break;
      }
      case SampleKind::Int32: {
        int32_t s = (int32_t)((double)v * 2147483647.0);
        memcpy(p, &s, 4);
        break;
      }
    }
  }

  // Linear resampling from the player's rate to the device rate (only when Windows would not
  // convert for us and the device rate changed after start).
  void resample(float* outSt, int frames) {
    const double step = (double)rate_.load() / (double)devRate_;
    float* src = srcBuf_.data();
    const int chunk = (int)(srcBuf_.size() / 2);
    if (!primed_) {
      pull(src, chunk);
      nextL_ = src[srcPos_ * 2];
      nextR_ = src[srcPos_ * 2 + 1];
      ++srcPos_;
      prevL_ = nextL_;
      prevR_ = nextR_;
      primed_ = true;
    }
    for (int i = 0; i < frames; ++i) {
      while (resFrac_ >= 1.0) {
        prevL_ = nextL_;
        prevR_ = nextR_;
        if (srcPos_ >= srcHave_) pull(src, chunk);
        nextL_ = src[srcPos_ * 2];
        nextR_ = src[srcPos_ * 2 + 1];
        ++srcPos_;
        resFrac_ -= 1.0;
      }
      float f = (float)resFrac_;
      outSt[i * 2] = prevL_ + (nextL_ - prevL_) * f;
      outSt[i * 2 + 1] = prevR_ + (nextR_ - prevR_) * f;
      resFrac_ += step;
    }
  }

  void pull(float* src, int chunk) {
    render_(src, chunk);
    srcHave_ = chunk;
    srcPos_ = 0;
  }

  Render render_;
  std::thread thread_;
  HANDLE audioEvent_ = nullptr, stopEvent_ = nullptr, reopenEvent_ = nullptr;
  mutable std::mutex m_;
  std::condition_variable cv_;
  bool startDone_ = false, startOk_ = false;
  std::string startErr_;
  std::string deviceName_;
  std::atomic<int> rate_{0};  // the player's rate; fixed after the first successful open

  ComPtr<IMMDeviceEnumerator> enumerator_;
  ComPtr<IMMDevice> device_;
  ComPtr<IAudioClient> client_;
  ComPtr<IAudioRenderClient> renderClient_;
  UINT32 bufferFrames_ = 0;
  int devRate_ = 0, devChannels_ = 2, devBytes_ = 4;
  SampleKind devKind_ = SampleKind::Float32;
  std::vector<float> scratch_;
  std::vector<float> srcBuf_;
  double resFrac_ = 0.0;
  int srcHave_ = 0, srcPos_ = 0;
  float prevL_ = 0, prevR_ = 0, nextL_ = 0, nextR_ = 0;
  bool primed_ = false;
};

}  // namespace

namespace wd {
std::unique_ptr<AudioOutput> platformCreateAudioOutput() { return std::unique_ptr<AudioOutput>(new WasapiOutput()); }
}  // namespace wd
