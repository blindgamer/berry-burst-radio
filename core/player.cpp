// Player: one connection thread per station "session", a lock-free ring to the audio thread,
// reconnects and follows stations that move or are taken over. See player.h.
#include "player.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include "catalog.h"
#include "common.h"
#include "directory.h"
#include "frames.h"
#include "ogg_vorbis.h"
#include "platform.h"
#include "recorder.h"
#include "resampler.h"
#include "stream.h"
#include "stream_scanner.h"

namespace wd {

// ---------- NOAA Weather Radio backups (player.h) ----------
namespace {
bool sameStream(const Station& a, const Station& b) {
  if (!a.key().empty() && a.key() == b.key()) return true;
  return !a.playUrl().empty() && toLower(a.playUrl()) == toLower(b.playUrl());
}
}  // namespace

WeatherBackups::WeatherBackups(const Station& chosen)
    : WeatherBackups(chosen, catalogTransmitterStreams(weatherTransmitterOf(chosen))) {}

WeatherBackups::WeatherBackups(const Station& chosen, const std::vector<Station>& transmitterStreams) {
  ring_.push_back(chosen);
  tried_.insert(chosen.key());
  std::string call = weatherTransmitterOf(chosen);
  if (call.empty()) return;  // not weather radio: no backups
  for (auto& s : transmitterStreams) {
    if (weatherTransmitterOf(s) != call) continue;  // only the same transmitter's, the same area's
    bool have = false;
    for (auto& r : ring_) have = have || sameStream(r, s);
    if (!have) ring_.push_back(s);
  }
}

bool WeatherBackups::next(const Station& failing, Station& out) {
  if (ring_.size() < 2) return false;
  size_t at = 0;
  for (size_t i = 0; i < ring_.size(); ++i)
    if (sameStream(ring_[i], failing)) {
      at = i;
      break;
    }
  tried_.insert(ring_[at].key());
  for (size_t k = 1; k < ring_.size(); ++k) {
    const Station& c = ring_[(at + k) % ring_.size()];
    if (tried_.count(c.key())) continue;
    tried_.insert(c.key());
    out = c;
    return true;
  }
  tried_.clear();  // every one tried: this round is over, and the next starts after the one failing now
  tried_.insert(ring_[at].key());
  return false;
}

void WeatherBackups::playedWell(const Station& playing) {
  tried_.clear();
  for (auto& r : ring_)
    if (sameStream(r, playing)) {
      tried_.insert(r.key());
      return;
    }
  tried_.insert(playing.key());
}

const char* playStateName(PlayState s) {
  switch (s) {
    case PlayState::Stopped: return "Stopped";
    case PlayState::Connecting: return "Connecting";
    case PlayState::Buffering: return "Buffering";
    case PlayState::Playing: return "Playing";
    case PlayState::Reconnecting: return "Reconnecting";
    case PlayState::Failed: return "Couldn't play";
  }
  return "";
}

namespace {

enum Phase { kConnecting = 0, kReconnecting = 1, kStreaming = 2, kFailed = 3 };

std::string simplifyName(const std::string& s) {
  std::string out;
  for (char c : toLower(s))
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (unsigned char)c >= 0x80) out += c;
  return out;
}

struct Session {
  uint64_t id = 0;
  int rate = 48000;                 // output rate the ring holds
  Station station;                  // guarded by Impl::m
  std::string title, streamInfo, message;  // guarded by Impl::m
  std::atomic<int> phase{kConnecting};
  std::atomic<bool> cancel{false};
  std::unique_ptr<StereoRing> ring;
  std::atomic<bool> playing{false};  // render side: outputting audio
  std::atomic<bool> gotAudio{false};
  std::atomic<int> targetFrames{0};
  std::atomic<bool> finished{false};
  std::atomic<bool> flush{false};    // render thread empties the ring (consumer-side clear is safe)
  std::thread thread;
  std::mutex srcMutex;
  StreamSource* src = nullptr;
  int64_t playingSinceMs = 0;
  std::atomic<int64_t> heard{0};  // frames taken from the ring: played, or emptied away when the stream dropped
  struct Song {
    int64_t at;  // where in the sound it starts (frames heard before it)
    std::string title;
  };
  std::deque<Song> songs;         // guarded by Impl::m: the song heard now, then those waiting in the ring
};

}  // namespace

struct Player::Impl {
  bool shutDown = false;        // shutdown() ran (UI thread only)
  bool leakOnDestroy = false;   // threads stuck in a blocking call still use this: never free it
  Directory* dir = nullptr;
  std::unique_ptr<AudioOutput> out;
  std::atomic<RadioDsp*> dspPtr{nullptr};
  std::unique_ptr<RadioDsp> dsp;
  std::atomic<int> rate{48000};
  std::atomic<bool> rateChanged{false};
  bool outputOk = false;
  std::string outputError;

  mutable std::mutex m;
  std::shared_ptr<Session> cur;
  std::deque<PlayerEvent> events;
  struct Retired {
    std::shared_ptr<Session> s;
    uint64_t renderMark;
  };
  std::vector<Retired> retired;
  struct RetiredDsp {
    std::unique_ptr<RadioDsp> d;
    uint64_t renderMark;
  };
  std::vector<RetiredDsp> retiredDsp;
  std::atomic<Session*> audioSess{nullptr};
  std::atomic<uint64_t> renderCount{0};

  // recording (recorder.h)
  std::shared_ptr<Recording> rec;             // guarded by m: the recording taking audio, if any
  std::atomic<Recording*> recAudio{nullptr};  // the audio thread's view (what you hear / the station's sound)
  std::atomic<bool> recStreamOn{false};       // the connection thread hands over the stream itself
  struct FinishingRec {
    std::shared_ptr<Recording> r;
    uint64_t renderMark;
    bool reported;
  };
  std::vector<FinishingRec> finishingRecs;    // guarded by m: stopped; the file is being finished
  RecordingStatus lastRec;                    // guarded by m
  RecordOptions recOpts;                      // guarded by m: to go on after a sound-card change
  uint64_t nextId = 1;

  std::atomic<float> volume{0.8f};
  std::atomic<bool> muted{false};
  std::atomic<int> bufferMs{3000};
  std::atomic<bool> autoReconnect{true};
  std::atomic<bool> tuningSounds{true};
  std::atomic<bool> radioActive{false};
  DspSettings dspSettings;

  // render-thread state
  float curGain = 0;
  uint64_t lastRenderSess = 0;
  int64_t notPlayingFrames = 0;
  std::atomic<float> peakL{0}, peakR{0};
  std::atomic<float> signal{1};
  std::atomic<int> hdLock{0};

  PlayState lastReported = PlayState::Stopped;
  PlayState lastMajor = PlayState::Stopped;  // last state other than Buffering
  uint64_t lastReportedSess = 0;

  static float gainFor(float v) {
    if (v <= 0.0005f) return 0;
    return (float)std::pow(10.0, (std::min(1.0f, v) - 1.0) * 50.0 / 20.0);
  }

  static void atomicMax(std::atomic<float>& a, float v) {
    float prev = a.load(std::memory_order_relaxed);
    while (prev < v && !a.compare_exchange_weak(prev, v, std::memory_order_relaxed)) {
    }
  }

  void render(float* o, int frames) {
    renderCount.fetch_add(1, std::memory_order_acq_rel);
    if (out && out->sampleRate() != rate.load(std::memory_order_relaxed)) {
      rateChanged = true;
      memset(o, 0, sizeof(float) * 2 * (size_t)frames);
      return;
    }
    Session* s = audioSess.load(std::memory_order_acquire);
    RadioDsp* d = dspPtr.load(std::memory_order_acquire);
    int n = 0;
    bool wantTuning = false;
    if (s) {
      if (s->id != lastRenderSess) {
        lastRenderSess = s->id;
        notPlayingFrames = 0;
        if (d) d->reset();
      }
      StereoRing& ring = *s->ring;
      if (s->flush.exchange(false)) {
        s->heard.fetch_add((int64_t)ring.available(), std::memory_order_relaxed);
        ring.clear();
      }
      if (!s->playing.load(std::memory_order_acquire)) {
        size_t avail = ring.available();
        size_t target = (size_t)std::max(1, s->targetFrames.load());
        if (s->gotAudio.load() && avail >= target) s->playing.store(true);
      }
      if (s->playing.load(std::memory_order_acquire)) {
        n = (int)ring.read(o, (size_t)frames);
        s->heard.fetch_add(n, std::memory_order_relaxed);
        if (n < frames) s->playing.store(false);
        notPlayingFrames = 0;
      } else {
        notPlayingFrames += frames;
        wantTuning = tuningSounds.load() && radioActive.load() && !s->cancel.load() && s->phase.load() != kFailed;
      }
    }
    if (n < frames) memset(o + (size_t)n * 2, 0, sizeof(float) * 2 * (size_t)(frames - n));
    Recording* rec = recAudio.load(std::memory_order_acquire);
    if (rec && n > 0 && rec->what() == RecordWhat::StationSound) rec->pushPcm(o, n);
    // The radio sound runs only on stream audio or tuning static: on silence it would add the radio's own
    // hiss and hum (e.g. after a station failed).
    if (d && s && (n > 0 || wantTuning)) {
      float t = 0;
      if (wantTuning) {
        int r = rate.load();
        // full static for the first 4 seconds of waiting, then quieter
        t = notPlayingFrames < (int64_t)r * 4 ? 1.0f : 0.3f;
      }
      d->setTuning(t);
      d->process(o, frames);
      signal.store(d->signalMeter(), std::memory_order_relaxed);
      hdLock.store(d->hdLockState(), std::memory_order_relaxed);
    }
    if (rec && n > 0 && rec->what() == RecordWhat::WhatYouHear) rec->pushPcm(o, n);  // before the volume
    // volume with a short ramp
    float target = muted.load() ? 0.0f : gainFor(volume.load());
    float g = curGain;
    float step = (target - g) / (float)std::max(1, frames);
    float pl = 0, pr = 0;
    for (int i = 0; i < frames; ++i) {
      g += step;
      float l = o[i * 2] * g, r = o[i * 2 + 1] * g;
      o[i * 2] = l;
      o[i * 2 + 1] = r;
      pl = std::max(pl, std::fabs(l));
      pr = std::max(pr, std::fabs(r));
    }
    curGain = target;
    atomicMax(peakL, pl);
    atomicMax(peakR, pr);
  }

  // ---------- events and state (thread-safe) ----------
  bool isCurrent(const Session* s) {
    return cur && cur.get() == s;  // caller holds m
  }
  void pushEvent(const Session* s, PlayerEvent e) {
    std::lock_guard<std::mutex> lk(m);
    if (!isCurrent(s)) return;
    if (events.size() > 100) events.pop_front();
    events.push_back(std::move(e));
  }
  void setPhase(Session* s, int phase, const std::string& msg) {
    std::lock_guard<std::mutex> lk(m);
    s->phase.store(phase);
    s->message = msg;
  }
  std::string nameOf(Session* s) {
    std::lock_guard<std::mutex> lk(m);
    return s->station.name.empty() ? std::string("the station") : s->station.name;
  }

  PlayState computeState(Session* s) const {
    if (!s) return PlayState::Stopped;
    int ph = s->phase.load();
    if (ph == kFailed) return PlayState::Failed;
    if (ph == kConnecting) return PlayState::Connecting;
    if (ph == kReconnecting) return PlayState::Reconnecting;
    return s->playing.load() ? PlayState::Playing : PlayState::Buffering;
  }

  // ---------- the connection thread ----------
  void run(std::shared_ptr<Session> s) {
    int attempt = 0;
    int64_t lastLookupMs = -10000000;
    bool everPlayed = false;
    std::unique_ptr<WeatherBackups> wx;  // a weather stream's backups, looked up when it first stops answering
    int wxRounds = 0;                    // rounds of them with none answering, since one last played well
    while (!s->cancel.load()) {
      Station st;
      {
        std::lock_guard<std::mutex> lk(m);
        st = s->station;
      }
      std::string name = st.name.empty() ? std::string("the station") : st.name;
      bool again = everPlayed || attempt > 0;
      setPhase(s.get(), again ? kReconnecting : kConnecting,
               (again ? "Reconnecting to " : "Connecting to ") + name + "...");
      std::vector<std::string> urls;
      if (!st.urlResolved.empty()) urls.push_back(st.urlResolved);
      if (!st.url.empty() && st.url != st.urlResolved) urls.push_back(st.url);
      std::string err;
      bool hardError = false, fatalFormat = false;
      std::unique_ptr<StreamSource> src;
      if (urls.empty()) err = "This station has no stream address";
      for (auto& u : urls) {
        if (s->cancel.load()) break;
        std::unique_ptr<StreamSource> trySrc(new StreamSource());
        {
          std::lock_guard<std::mutex> lk(s->srcMutex);
          s->src = trySrc.get();
        }
        std::string e;
        bool ok = trySrc->open(u, st.codec, &s->cancel, e);
        if (ok) {
          src = std::move(trySrc);
          break;
        }
        {
          std::lock_guard<std::mutex> lk(s->srcMutex);
          s->src = nullptr;
        }
        logf("player: open %s failed: %s", u.c_str(), e.c_str());
        err = e;
      }
      if (s->cancel.load()) break;
      if (src) {
        streamLoop(s, *src, st, err, everPlayed, attempt);
        {
          std::lock_guard<std::mutex> lk(s->srcMutex);
          s->src = nullptr;
        }
        src.reset();
      }
      if (s->cancel.load()) break;

      // ---- it failed or dropped ----
      if (attempt == 0) {  // it played well before this, or it's the first try: a fresh round of backups
        if (wx) wx->playedWell(st);
        wxRounds = 0;
      }
      s->playing.store(false);
      s->gotAudio.store(false);
      s->flush.store(true);
      {  // the sound waiting in the buffer is dropped: a song a recording waited to hear starts with the next sound
        std::lock_guard<std::mutex> lk(m);
        if (isCurrent(s.get()) && rec) rec->songChangesNow();
      }
      s->playingSinceMs = 0;  // after a reconnect, playing well is counted again from the start
      std::string lower = toLower(err);
      fatalFormat = lower.find("can't play") != std::string::npos || lower.find("web page") != std::string::npos ||
                    lower.find("encrypted") != std::string::npos || lower.find("couldn't recognise") != std::string::npos ||
                    lower.find("no stream address") != std::string::npos;
      hardError = fatalFormat || lower.find("no longer exists") != std::string::npos ||
                  lower.find("lookup failed") != std::string::npos || lower.find("refused") != std::string::npos;
      ++attempt;
      if (!autoReconnect.load()) {
        setPhase(s.get(), kFailed, "Couldn't play " + name + ": " + err);
        PlayerEvent e;
        e.kind = PlayerEventKind::Error;
        e.state = PlayState::Failed;
        e.text = "Couldn't play " + name + ". " + err + ".";
        pushEvent(s.get(), e);
        break;
      }
      // Look the station up again: new address, taken over / renamed, or a new listing.
      bool switched = false;
      if (!st.uuid.empty() && dir && (attempt >= 2 || hardError) && monoMs() - lastLookupMs > 60000 &&
          isInternetOnlyUuid(st.uuid)) {
        // An internet-only station: its source (laut.fm, SomaFM, the Icecast directory) may know its new address.
        // It stays on the Internet Radio list either way: one that's down now may be back in a minute.
        lastLookupMs = monoMs();
        setPhase(s.get(), kReconnecting, "Looking for a new stream address for " + name + "...");
        Station rep;
        std::string e;
        if (relinkInternetStream(st, rep, e))
          switched = switchStation(s, st, rep, PlayerEventKind::StationMoved,
                                   name + " moved to a new stream address. Reconnecting.");
      } else if (!st.uuid.empty() && dir && (attempt >= 2 || hardError) && monoMs() - lastLookupMs > 60000) {
        lastLookupMs = monoMs();
        setPhase(s.get(), kReconnecting, "Looking up " + name + " in the station directory...");
        std::vector<Station> found;
        std::string e;
        if (dir->byUuids({st.uuid}, found, e)) {
          if (found.empty()) {
            Station rep;
            if (dir->findReplacement(st, rep, e)) {
              switched = switchStation(s, st, rep, PlayerEventKind::StationReplaced,
                                       name + " has a new listing in the station directory. Switching to it.");
            }
          } else {
            const Station& nw = found[0];
            bool nameChanged = simplifyName(nw.name) != simplifyName(st.name);
            bool urlChanged = nw.url != st.url || nw.urlResolved != st.urlResolved;
            if (nameChanged) {
              switched = switchStation(s, st, nw, PlayerEventKind::StationReplaced,
                                       name + " is now " + nw.name + ". Switching to " + nw.name + ".");
            } else if (urlChanged) {
              switched = switchStation(s, st, nw, PlayerEventKind::StationMoved,
                                       name + " moved to a new stream address. Reconnecting.");
            }
          }
        } else {
          logf("player: directory lookup failed: %s", e.c_str());
        }
      }
      if (switched) {
        attempt = 0;
        continue;
      }
      // NOAA Weather Radio: a stream that isn't answering hands over to a backup stream, another stream of the same
      // transmitter (the same broadcast, for the same area), in turn and at once. One with no backup keeps trying
      // the stream it has. Each switch is said in the first round; after a round with none answering, that's said
      // once, and the rounds go on with longer waits between them.
      bool saidStillTrying = false;
      if ((attempt >= 2 || hardError) && !weatherTransmitterOf(st).empty()) {
        if (!wx) wx.reset(new WeatherBackups(st));
        Station nx;
        if (wx->any()) {
          if (wx->next(st, nx)) {
            std::string say = wxRounds == 0 ? name + " isn't answering. Switching to a backup stream of the same "
                                                     "transmitter: " + nx.name + "."
                                            : std::string();
            if (switchStation(s, st, nx, PlayerEventKind::BackupStream, say)) continue;
          } else if (wxRounds++ == 0) {
            PlayerEvent e;
            e.kind = PlayerEventKind::StateChanged;
            e.state = PlayState::Reconnecting;
            e.text = format("None of the %d streams of this transmitter is answering. Still trying them.",
                            (int)wx->count());
            pushEvent(s.get(), e);
            saidStillTrying = true;
          }
        }
      }
      if (fatalFormat) {
        setPhase(s.get(), kFailed, "Couldn't play " + name + ": " + err);
        PlayerEvent e;
        e.kind = PlayerEventKind::Error;
        e.state = PlayState::Failed;
        e.text = "Couldn't play " + name + ". " + err + ".";
        pushEvent(s.get(), e);
        break;
      }
      int delay = attempt <= 1 ? 1 : attempt == 2 ? 2 : attempt == 3 ? 4 : attempt == 4 ? 8 : attempt < 8 ? 15 : 30;
      setPhase(s.get(), kReconnecting,
               format("Lost %s (%s). Trying again in %d second%s, attempt %d.", name.c_str(), err.c_str(), delay,
                      delay == 1 ? "" : "s", attempt));
      if (attempt == 1 || (attempt == 5 && !saidStillTrying)) {
        PlayerEvent e;
        e.kind = PlayerEventKind::StateChanged;
        e.state = PlayState::Reconnecting;
        e.text = attempt == 1 ? "Lost " + name + ". Reconnecting." : "Still trying to reach " + name + ".";
        pushEvent(s.get(), e);
      }
      for (int i = 0; i < delay * 10 && !s->cancel.load(); ++i) sleepMs(100);
    }
    s->finished.store(true);
  }

  bool switchStation(const std::shared_ptr<Session>& s, const Station& old, const Station& nw, PlayerEventKind kind,
                     const std::string& text) {
    {
      std::lock_guard<std::mutex> lk(m);
      if (!isCurrent(s.get())) return false;
      s->station = nw;
      s->title.clear();
    }
    PlayerEvent e;
    e.kind = kind;
    e.text = text;
    e.station = nw;
    e.oldKey = old.key();
    pushEvent(s.get(), e);
    logf("player: %s", (text.empty() ? "now playing " + nw.name : text).c_str());
    return true;
  }

  void streamLoop(const std::shared_ptr<Session>& s, StreamSource& src, Station& st, std::string& err, bool& everPlayed,
                  int& attempt) {
    std::string name = st.name.empty() ? (src.icyName().empty() ? std::string("the station") : src.icyName()) : st.name;
    if (st.name.empty() && !src.icyName().empty()) {
      std::lock_guard<std::mutex> lk(m);
      s->station.name = src.icyName();
    }
    // A permanent redirect on the station's own address: remember the new one.
    if (src.permanentMove() && !src.isHls() && src.finalUrl() != st.urlResolved && autoReconnect.load()) {
      Station nw = st;
      nw.urlResolved = src.finalUrl();
      switchStation(s, st, nw, PlayerEventKind::StationMoved, name + " moved to a new stream address.");
      st = nw;
    }
    std::unique_ptr<Decoder> dec = createDecoder(src.codec());
    if (!dec || !dec->open(src.codec(), err)) {
      if (err.empty()) err = "the decoder couldn't start";
      err = "Berry Burst Radio can't play this kind of stream here (" + err + ")";
      return;
    }
    setPhase(s.get(), kStreaming, "Buffering " + name + "...");
    Resampler rs;
    std::vector<float> stereo, resampled;
    double driftSmooth = 1.0;
    bool hls = src.isHls();
    int outRate = s->rate;
    bool infoSet = false;
    int64_t lastProgress = monoMs();
    double decodedSecs = 0;  // audio in the bytes just read, for a recording of the stream itself
    auto onPcm = [&](const PcmBlock& b) {
      if (b.frames <= 0 || b.sampleRate <= 0 || b.channels <= 0) return;
      decodedSecs += (double)b.frames / b.sampleRate;
      stereo.resize((size_t)b.frames * 2);
      for (int i = 0; i < b.frames; ++i) {
        if (b.channels == 1) {
          stereo[(size_t)i * 2] = stereo[(size_t)i * 2 + 1] = b.data[i];
        } else {
          stereo[(size_t)i * 2] = b.data[(size_t)i * (size_t)b.channels];
          stereo[(size_t)i * 2 + 1] = b.data[(size_t)i * (size_t)b.channels + 1];
        }
      }
      if (!infoSet) {
        infoSet = true;
        std::string info = dec->formatName();
        int kbps = src.icyBitrate() > 0 ? src.icyBitrate() : st.bitrate;
        if (kbps > 0) info += format(" %d kbps", kbps);
        info += format(", %.1f kHz, %s", b.sampleRate / 1000.0, b.channels == 1 ? "mono" : "stereo");
        if (hls) info += ", HLS";
        std::lock_guard<std::mutex> lk(m);
        s->streamInfo = info;
      }
      rs.setRates(b.sampleRate, outRate);
      if (!hls && s->playing.load()) {
        double fill = (double)s->ring->available();
        double target = std::max(1.0, (double)s->targetFrames.load());
        double e = (fill - target) / std::max(target, (double)outRate);
        double want = 1.0 + std::max(-0.003, std::min(0.003, e * 0.01));
        driftSmooth += (want - driftSmooth) * 0.05;
        rs.setDrift(driftSmooth);
      } else {
        rs.setDrift(1.0);
      }
      resampled.clear();
      rs.process(stereo.data(), b.frames, resampled);
      size_t frames = resampled.size() / 2, off = 0;
      while (off < frames && !s->cancel.load()) {
        off += s->ring->write(resampled.data() + off * 2, frames - off);
        if (off < frames) sleepMs(15);
      }
      s->gotAudio.store(true);
      lastProgress = monoMs();
    };
    // The stream itself, for a recording of it exactly as sent. The buffer holds sound that arrived up to 40 seconds
    // before it is heard, so what arrived lately is kept: a recording starts with the part heard at that moment,
    // and takes each part once it has been heard (so it also ends with what was heard).
    struct Chunk {
      std::string bytes;
      double secs;
      uint64_t seq;
    };
    std::deque<Chunk> recent;
    double recentSecs = 0;
    uint64_t nextSeq = 0, recNext = 0;
    std::shared_ptr<Recording> recNow;
    // An Ogg stream is followed page by page as it is heard, so that a recording, wherever it starts, starts with
    // the stream's headers in effect at that point (a file without them doesn't play).
    std::unique_ptr<OggRecordFilter> oggPages;
    if (src.codec() == Codec::Vorbis) oggPages.reset(new OggRecordFilter());
    uint64_t oggNext = 0;
    bool oggBegin = false;
    double oggSecs = 0;
    // Split by song: the parts of the stream new songs start with (their titles came with them). An MP3 or AAC
    // song's file starts on its first whole frame; an Ogg song's with the first page of its own stream.
    struct SongStart {
      uint64_t seq;
      std::string title;
    };
    std::deque<SongStart> songStarts;
    auto songAt = [&](uint64_t seq) -> const std::string* {
      for (auto& x : songStarts)
        if (x.seq == seq) return &x.title;
      return nullptr;
    };
    bool alignNext = false;          // the recording's first file starts on a whole frame
    bool oggSplit = false;           // an Ogg song's file starts with the next stream to begin
    std::string oggSplitTitle;
    uint64_t oggSplitSeq = 0, oggSongNext = 0;  // the part it was asked for in; songs from oggSongNext on are to come
    bool oggFirstSong = false;       // the recording's first part: the song heard first may begin in it
    auto feedRecording = [&](const uint8_t* p, size_t n, double secs, bool all) {
      if (n > 0) {
        recent.push_back({std::string((const char*)p, n), secs, nextSeq++});
        recentSecs += secs;
        while (recentSecs > 50 && recent.size() > 1) {
          recentSecs -= recent.front().secs;
          recent.pop_front();
        }
      }
      std::shared_ptr<Recording> r;
      if (recStreamOn.load()) {
        std::lock_guard<std::mutex> lk(m);
        if (isCurrent(s.get()) && rec && rec->what() == RecordWhat::StreamAsSent) r = rec;
      }
      if (recent.empty() || (!r && !oggPages)) {
        recNow = r;
        return;
      }
      // the part heard now: the newest parts are still waiting in the buffer
      double ahead = (double)s->ring->available() / std::max(1, outRate), sum = 0;
      size_t head = 0;
      for (size_t k = recent.size(); k-- > 0;) {
        sum += recent[k].secs;
        if (sum > ahead) {
          head = k;
          break;
        }
      }
      if (all) head = recent.size() - 1;  // the connection ended: everything left will still be heard
      uint64_t headSeq = recent[head].seq;
      while (songStarts.size() > 1 && songStarts[1].seq <= recent.front().seq) songStarts.pop_front();
      if (r != recNow) {
        recNow = r;
        recNext = headSeq;
        oggBegin = r != nullptr;
        oggSecs = 0;
        alignNext = r != nullptr;
        oggSplit = false;
        oggFirstSong = false;
        oggSongNext = headSeq + 1;  // a song heard already names the first file instead
        if (oggPages) oggPages->cancelNextFile();
        if (r && r->splitsBySong()) {  // the song heard now names the first file
          std::string now;
          for (auto& x : songStarts)
            if (x.seq <= headSeq) now = x.title;
          if (!now.empty()) r->songChangeBytes(now);
        }
      }
      bool split = recNow && recNow->splitsBySong();
      if (oggPages) {
        if (oggNext < recent.front().seq) {  // a part went by unheard (it can't be followed now)
          oggPages->gap();
          oggNext = recent.front().seq;
        }
        for (auto& c : recent) {
          if (c.seq < oggNext || c.seq > headSeq) continue;
          bool take = recNow && c.seq >= recNext;
          if (take && oggBegin) {
            oggPages->beginFile();
            oggBegin = false;
            // Split by song: the song heard first may begin in this part (its title came with it). Its file then
            // starts with the song's own first page, without the last moment of the song before (one Ogg stream in
            // each file: some players play only a file's first).
            const std::string* song = split && !oggSplit ? songAt(c.seq) : nullptr;
            if (song) {
              oggFirstSong = true;
              oggSplitTitle = *song;
              oggPages->beginNextFile(true);
            }
          } else if (take && split && !oggSplit) {
            // The next song's stream begins in the part its title came with, or in the one before (its first page
            // can come just before the page with the title). Each song is asked for once.
            for (uint64_t q : {c.seq, c.seq + 1}) {
              const std::string* song = q >= oggSongNext ? songAt(q) : nullptr;
              if (!song) continue;
              oggSplit = true;
              oggSplitTitle = *song;
              oggSplitSeq = c.seq;
              oggSongNext = q + 1;
              oggPages->beginNextFile(true);
              break;
            }
          }
          if (take && oggSplit && c.seq > oggSplitSeq + 2) oggPages->beginNextFile(false);  // no new stream began
          std::string out;
          size_t nextFile = std::string::npos;
          oggPages->feed((const uint8_t*)c.bytes.data(), c.bytes.size(), take ? &out : nullptr, &nextFile);
          oggNext = c.seq + 1;
          if (!take) continue;
          oggSecs += c.secs;
          if (oggFirstSong) {
            oggFirstSong = false;
            oggPages->cancelNextFile();  // no stream began in this part: the file starts the way it did
            if (nextFile != std::string::npos) {
              out.erase(0, nextFile);
              recNow->songChangeBytes(oggSplitTitle);  // nothing is in the file yet: it takes the song's name
            }
          } else if (oggSplit && nextFile != std::string::npos) {
            oggSplit = false;
            if (nextFile > 0) recNow->pushBytes((const uint8_t*)out.data(), nextFile, Codec::Vorbis, 0);
            recNow->songChangeBytes(oggSplitTitle);
            out.erase(0, nextFile);
          }
          if (!out.empty()) {
            recNow->pushBytes((const uint8_t*)out.data(), out.size(), Codec::Vorbis, oggSecs);
            oggSecs = 0;
          }
          recNext = c.seq + 1;
        }
        return;
      }
      for (auto& c : recent) {
        if (c.seq < recNext || c.seq > headSeq) continue;
        const uint8_t* p = (const uint8_t*)c.bytes.data();
        size_t len = c.bytes.size(), cut = 0;
        const std::string* song = split ? songAt(c.seq) : nullptr;
        if (song || alignNext) {  // the file starts on a whole frame; the song before gets the end of its last one
          cut = firstFrameStart(p, len, src.codec());
          if (cut >= len) cut = 0;
        }
        double secs = c.secs, before = len ? c.secs * (double)cut / (double)len : 0;
        if (cut > 0 && !alignNext) recNow->pushBytes(p, cut, src.codec(), before);
        alignNext = false;
        if (song) recNow->songChangeBytes(*song);
        recNow->pushBytes(p + cut, len - cut, src.codec(), secs - before);
        recNext = c.seq + 1;
      }
    };
    std::vector<uint8_t> buf(16384);
    int64_t streamStart = monoMs();
    while (!s->cancel.load()) {
      bool disc = false;
      int n = src.read(buf.data(), (int)buf.size(), disc);
      if (n <= 0) {
        err = src.error();
        if (err.empty()) err = "the station stopped sending";
        break;
      }
      if (disc) {
        dec->reset();
        rs.reset();
      }
      // A song's title comes with the bytes it starts with. Their sound goes in the buffer after the sound waiting
      // there now, so a recording split by song starts the song's file when that sound is heard.
      std::string t;
      bool newTitle = src.takeTitle(t);
      if (newTitle) {
        int64_t ahead = (int64_t)s->ring->available();
        std::shared_ptr<Recording> soundRec;
        {
          std::lock_guard<std::mutex> lk(m);
          if (!isCurrent(s.get())) continue;
          s->title = t;
          if (!t.empty()) {
            int64_t heardNow = s->heard.load(std::memory_order_relaxed);
            s->songs.push_back({heardNow + ahead, t});
            while (s->songs.size() > 1 && s->songs[1].at <= heardNow) s->songs.pop_front();  // keep the one heard now
            while (s->songs.size() > 50) s->songs.pop_front();
            if (rec && rec->splitsBySong() && rec->what() != RecordWhat::StreamAsSent) soundRec = rec;
          }
        }
        if (soundRec) soundRec->songChange(t, ahead);
        if (!t.empty()) {
          songStarts.push_back({nextSeq, t});  // the part these bytes become
          while (songStarts.size() > 50) songStarts.pop_front();
        }
      }
      std::string derr;
      decodedSecs = 0;
      if (!dec->feed(buf.data(), (size_t)n, onPcm, derr)) {
        err = "the audio couldn't be decoded (" + derr + ")";
        break;
      }
      feedRecording(buf.data(), (size_t)n, decodedSecs, false);
      if (!s->gotAudio.load() && monoMs() - streamStart > 20000) {
        err = "the station sent no playable audio";
        break;
      }
      if (newTitle && !t.empty()) {
        PlayerEvent e;
        e.kind = PlayerEventKind::TitleChanged;
        e.text = t;
        pushEvent(s.get(), e);
      }
      if (s->playing.load()) {
        if (!everPlayed) everPlayed = true;
        if (s->playingSinceMs == 0) s->playingSinceMs = monoMs();
        if (monoMs() - s->playingSinceMs > 15000) attempt = 0;  // healthy again: fresh retry count
      }
      (void)lastProgress;
    }
    feedRecording(nullptr, 0, 0, true);
  }

  // The recording stops taking audio; its file is finished on its own thread (caller holds m).
  void finishRecordingLocked() {
    if (!rec) return;
    recAudio.store(nullptr, std::memory_order_release);
    recStreamOn = false;
    rec->finish();
    finishingRecs.push_back({rec, renderCount.load(), false});
    rec.reset();
  }

  void reap(bool all) {
    uint64_t rc = renderCount.load();
    for (size_t i = 0; i < finishingRecs.size();) {
      auto& f = finishingRecs[i];
      if (!f.reported && f.r->done()) {
        f.reported = true;
        lastRec = f.r->status();
        PlayerEvent e;
        e.kind = PlayerEventKind::RecordingFinished;
        e.recording = lastRec;
        if (events.size() > 100) events.pop_front();
        events.push_back(e);
      }
      bool renderDone = all || !outputOk || rc >= f.renderMark + 2;
      if ((f.reported || all) && renderDone) finishingRecs.erase(finishingRecs.begin() + (long)i);
      else ++i;
    }
    for (size_t i = 0; i < retired.size();) {
      auto& r = retired[i];
      bool renderDone = all || !outputOk || rc >= r.renderMark + 2;
      if (r.s->finished.load() && renderDone) {
        if (r.s->thread.joinable()) r.s->thread.join();
        retired.erase(retired.begin() + (long)i);
      } else {
        ++i;
      }
    }
    for (size_t i = 0; i < retiredDsp.size();) {
      if (all || !outputOk || rc >= retiredDsp[i].renderMark + 2)
        retiredDsp.erase(retiredDsp.begin() + (long)i);
      else
        ++i;
    }
  }
};

static std::function<std::unique_ptr<AudioOutput>()> g_testOutputFactory;
void setAudioOutputFactoryForTesting(std::function<std::unique_ptr<AudioOutput>()> factory) {
  g_testOutputFactory = std::move(factory);
}

Player::Player(Directory* directory) : impl_(new Impl) { impl_->dir = directory; }

Player::~Player() {
  shutdown();
  if (impl_ && impl_->leakOnDestroy) (void)impl_.release();  // the app is quitting; stuck threads keep it
}

bool Player::init(std::string& err) {
  Impl* I = impl_.get();
  I->out = g_testOutputFactory ? g_testOutputFactory() : platformCreateAudioOutput();
  if (!I->out) {
    err = "No sound output is available";
    I->outputError = err;
    return false;
  }
  if (!I->out->start([I](float* o, int frames) { I->render(o, frames); }, err)) {
    I->outputError = err.empty() ? "The sound device couldn't be opened" : err;
    logf("player: audio output failed: %s", I->outputError.c_str());
    return false;
  }
  I->outputOk = true;
  int r = I->out->sampleRate();
  if (r <= 0) r = 48000;
  I->rate = r;
  I->dsp.reset(new RadioDsp(r));
  I->dsp->setSettings(I->dspSettings);
  I->dspPtr.store(I->dsp.get());
  logf("player: output '%s' at %d Hz", I->out->deviceName().c_str(), r);
  return true;
}

void Player::shutdown() {
  Impl* I = impl_.get();
  if (!I || I->shutDown) return;
  I->shutDown = true;
  stop();
  if (I->out) I->out->stop();
  I->outputOk = false;
  // A recording finishes its file (no more sound comes in now).
  std::vector<std::shared_ptr<Recording>> recs;
  {
    std::lock_guard<std::mutex> lk(I->m);
    for (auto& f : I->finishingRecs) recs.push_back(f.r);
  }
  int64_t recDeadline = monoMs() + 10000;
  for (auto& r : recs)
    while (!r->done() && monoMs() < recDeadline) sleepMs(20);
  // Wait a little for connection threads; leave the rest behind (the app is quitting).
  int64_t deadline = monoMs() + 3000;
  bool allDone = false;
  for (;;) {
    {
      std::lock_guard<std::mutex> lk(I->m);
      allDone = true;
      for (auto& r : I->retired)
        if (!r.s->finished.load()) allDone = false;
    }
    if (allDone || monoMs() > deadline) break;
    sleepMs(50);
  }
  if (allDone) {
    std::lock_guard<std::mutex> lk(I->m);
    I->reap(true);
    I->out.reset();
  } else {
    // Threads still blocked (e.g. in a DNS lookup) use Impl: keep it alive for good. impl_ keeps pointing at
    // it, so a late call (a meter timer firing while Windows logs off) still finds a valid player.
    for (auto& r : I->retired)
      if (r.s->thread.joinable()) r.s->thread.detach();
    I->leakOnDestroy = true;
  }
}

void Player::play(const Station& station) {
  Impl* I = impl_.get();
  if (I->shutDown) return;
  stop();
  auto s = std::make_shared<Session>();
  {
    std::lock_guard<std::mutex> lk(I->m);
    s->id = I->nextId++;
    s->rate = I->rate.load();
    s->station = station;
    s->ring.reset(new StereoRing((size_t)s->rate * 40));
    s->targetFrames = (int)((int64_t)I->bufferMs.load() * s->rate / 1000);
    if (!I->outputOk) {
      s->phase = kFailed;
      s->message = "Couldn't play " + station.name + ": " + I->outputError;
      s->finished = true;
      I->cur = s;
      PlayerEvent e;
      e.kind = PlayerEventKind::Error;
      e.state = PlayState::Failed;
      e.text = "Couldn't play. " + I->outputError + ".";
      I->events.push_back(e);
      return;
    }
    I->cur = s;
  }
  I->audioSess.store(s.get(), std::memory_order_release);
  s->thread = std::thread([I, s] { I->run(s); });
}

void Player::stop() {
  Impl* I = impl_.get();
  std::shared_ptr<Session> old;
  {
    std::lock_guard<std::mutex> lk(I->m);
    I->finishRecordingLocked();
    old = I->cur;
    I->cur.reset();
  }
  I->audioSess.store(nullptr, std::memory_order_release);
  if (!old) return;
  old->cancel.store(true);
  {
    std::lock_guard<std::mutex> lk(old->srcMutex);
    if (old->src) old->src->cancel();
  }
  std::lock_guard<std::mutex> lk(I->m);
  I->retired.push_back({old, I->renderCount.load()});
}

bool Player::startRecording(const RecordOptions& o, std::string& err) {
  Impl* I = impl_.get();
  stopRecording();
  RecordOptions opt = o;
  int64_t heardAt = 0;
  {
    std::lock_guard<std::mutex> lk(I->m);
    if (I->shutDown || !I->cur || I->computeState(I->cur.get()) == PlayState::Failed) {
      err = "nothing is playing";
      return false;
    }
    if (opt.splitBySong) {  // the first file is named after the song heard now (a newer title can be waiting)
      Session* s = I->cur.get();
      heardAt = s->heard.load(std::memory_order_relaxed);
      opt.song.clear();
      for (auto& x : s->songs)
        if (x.at <= heardAt) opt.song = x.title;
    }
  }
  auto r = std::make_shared<Recording>(opt, I->rate.load());
  if (!r->start(err)) return false;
  std::lock_guard<std::mutex> lk(I->m);
  I->rec = r;
  I->recOpts = o;
  if (o.what == RecordWhat::StreamAsSent) {
    I->recStreamOn = true;  // songs in the stream start their files as their parts are heard (streamLoop)
  } else {
    I->recAudio.store(r.get(), std::memory_order_release);
    if (opt.splitBySong && I->cur) {  // songs still waiting in the buffer start their files when they are heard
      Session* s = I->cur.get();
      int64_t now = s->heard.load(std::memory_order_relaxed);
      for (auto& x : s->songs)
        if (x.at > heardAt) r->songChange(x.title, x.at - now);
    }
  }
  return true;
}

void Player::stopRecording() {
  Impl* I = impl_.get();
  std::lock_guard<std::mutex> lk(I->m);
  I->finishRecordingLocked();
}

bool Player::recording() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return impl_->rec != nullptr;
}

RecordingStatus Player::recordingStatus() const {
  std::lock_guard<std::mutex> lk(impl_->m);
  return impl_->rec ? impl_->rec->status() : impl_->lastRec;
}

bool Player::active() const {
  PlayState s = status().state;
  return s == PlayState::Connecting || s == PlayState::Buffering || s == PlayState::Playing || s == PlayState::Reconnecting;
}

void Player::setVolume(float v) { impl_->volume = std::max(0.0f, std::min(1.0f, v)); }
float Player::volume() const { return impl_->volume.load(); }
void Player::setMuted(bool m) { impl_->muted = m; }
bool Player::muted() const { return impl_->muted.load(); }

void Player::setDsp(const DspSettings& s) {
  Impl* I = impl_.get();
  {
    std::lock_guard<std::mutex> lk(I->m);
    I->dspSettings = s;
  }
  I->radioActive = !(s.bypass || s.profileId == kOriginalProfileId);
  RadioDsp* d = I->dspPtr.load();
  if (d) d->setSettings(s);
}

void Player::setBufferMs(int ms) {
  Impl* I = impl_.get();
  ms = std::max(1000, std::min(15000, ms));
  I->bufferMs = ms;
  std::lock_guard<std::mutex> lk(I->m);
  if (I->cur) I->cur->targetFrames = (int)((int64_t)ms * I->cur->rate / 1000);
}

void Player::setAutoReconnect(bool on) { impl_->autoReconnect = on; }
void Player::setTuningSounds(bool on) { impl_->tuningSounds = on; }

PlayerStatus Player::status() const {
  Impl* I = impl_.get();
  PlayerStatus st;
  std::lock_guard<std::mutex> lk(I->m);
  Session* s = I->cur.get();
  st.state = I->computeState(s);
  if (s) {
    st.station = s->station;
    st.title = s->title;
    st.streamInfo = s->streamInfo;
    st.message = s->message;
    if (st.state == PlayState::Playing) st.message = "Playing " + (s->station.name.empty() ? std::string("the station") : s->station.name);
    else if (st.state == PlayState::Buffering && s->gotAudio.load()) st.message = "Buffering " + s->station.name + "...";
    st.bufferedMs = (int)((int64_t)s->ring->available() * 1000 / std::max(1, s->rate));
    st.bufferTargetMs = (int)((int64_t)s->targetFrames.load() * 1000 / std::max(1, s->rate));
  } else {
    st.message = "Stopped";
  }
  st.levelL = I->peakL.exchange(0);
  st.levelR = I->peakR.exchange(0);
  st.signal = I->radioActive.load() ? I->signal.load() : 1.0f;
  st.hdLock = I->radioActive.load() && st.state == PlayState::Playing ? I->hdLock.load() : 0;
  if (st.hdLock && s) {  // say why an HD radio is quiet, or still on analog, for its first few seconds
    std::string hd = s->station.hdChannel();
    if (hd.size() != 3) hd = "HD Radio";
    if (st.hdLock == 2) st.message = "Locking on to the " + hd + " signal...";
    else st.message += ", on analog FM until the radio locks on to HD Radio";
  }
  return st;
}

bool Player::popEvent(PlayerEvent& e) {
  Impl* I = impl_.get();
  // housekeeping happens here: the UI polls this a few times a second
  bool restart = false, restartRec = false;
  Station restartStation;
  RecordOptions recOpts;
  {
    std::lock_guard<std::mutex> lk(I->m);
    // a recording that stopped by itself (the disk is full) or whose station failed or stopped
    if (I->rec && (I->rec->done() || !I->cur || I->computeState(I->cur.get()) == PlayState::Failed))
      I->finishRecordingLocked();
    I->reap(false);
    if (I->rateChanged.load() && I->out) {
      int r = I->out->sampleRate();
      if (r > 0 && r != I->rate.load()) {
        logf("player: output rate changed %d -> %d", I->rate.load(), r);
        RadioDsp* nd = new RadioDsp(r);
        nd->setSettings(I->dspSettings);
        I->retiredDsp.push_back({std::move(I->dsp), I->renderCount.load()});
        I->dsp.reset(nd);
        I->rate = r;
        I->dspPtr.store(nd);
        if (I->cur && I->computeState(I->cur.get()) != PlayState::Failed) {
          restart = true;
          restartStation = I->cur->station;
          restartRec = I->rec != nullptr;  // the recording goes on in a new file at the new rate
          recOpts = I->recOpts;
        }
      }
      I->rateChanged = false;
    }
    // state change events: "Connecting to X." on a new station, "Playing X." when sound starts
    // (not again after a short buffering pause).
    Session* s = I->cur.get();
    PlayState now = I->computeState(s);
    uint64_t sid = s ? s->id : 0;
    if (now != I->lastReported || sid != I->lastReportedSess) {
      bool newSession = sid != I->lastReportedSess;
      I->lastReported = now;
      I->lastReportedSess = sid;
      if (newSession) I->lastMajor = PlayState::Stopped;
      if (s && now != PlayState::Buffering && now != I->lastMajor) {
        I->lastMajor = now;
        std::string name = s->station.name.empty() ? std::string("the station") : s->station.name;
        PlayerEvent ev;
        ev.kind = PlayerEventKind::StateChanged;
        ev.state = now;
        if (now == PlayState::Playing) ev.text = "Playing " + name + ".";
        else if (now == PlayState::Connecting) ev.text = "Connecting to " + name + ".";
        if (!ev.text.empty()) I->events.push_back(ev);
      }
    }
  }
  if (restart) {
    play(restartStation);
    std::string err;
    if (restartRec && !startRecording(recOpts, err)) logf("player: recording couldn't go on: %s", err.c_str());
  }
  std::lock_guard<std::mutex> lk(I->m);
  if (I->events.empty()) return false;
  e = I->events.front();
  I->events.pop_front();
  return true;
}

int Player::outputRate() const { return impl_->rate.load(); }
std::string Player::outputDevice() const {
  return impl_->out && impl_->outputOk ? impl_->out->deviceName() : std::string("(none)");
}

}  // namespace wd
