// wdcli — command-line test of Berry Burst Radio's whole core on the Mac (no window, no speakers).
//   wdcli selftest [--audio]            the same checks as "Berry Burst Radio.exe --selftest"
//   wdcli rectest DIR                   writes WAV, FLAC and AAC test recordings into DIR and keeps them
//   wdcli inetlist                      the internet-only list and scanner, offline
//   wdcli inetscan DIR [--no-icecast]   one real scan of laut.fm, SomaFM and the Icecast directory; its files
//                                       (the list's changes, the Icecast index) go in DIR, not the app's folder
//   wdcli search NAME [COUNTRYCODE]     search the directory
//   wdcli hd [STATE]                    HD Radio stations in the US
//   wdcli play URL|UUID [--seconds N] [--name NAME] [--tags TAGS] [--profile ID] [--reception R] [--hd N] [--wav FILE]
//                                       runs the real Player into a WAV file (not the speakers)
//   wdcli oggwav IN.ogg OUT.wav [CHUNK]  decodes an Ogg Vorbis file with the app's own decoder into a 32-bit float
//                                       WAV, fed CHUNK bytes at a time (default 4096); also its titles, and an
//                                       Ogg file as "record the stream as sent" makes it from the middle
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

#include "app_core.h"
#include "catalog.h"
#include "ogg_vorbis.h"
#include "common.h"
#include "directory.h"
#include "platform.h"
#include "recorder.h"
#include "player.h"
#include "selftest.h"
#include "stream_scanner.h"

using namespace wd;

namespace {

// A pretend sound card: pulls audio in real time and writes it to a WAV file.
class WavOutput : public AudioOutput {
 public:
  explicit WavOutput(std::string path) : path_(std::move(path)) {}
  ~WavOutput() override { stop(); }
  bool start(Render render, std::string& err) override {
    render_ = std::move(render);
    if (!path_.empty()) {
      f_ = fopen(path_.c_str(), "wb");
      if (!f_) {
        err = "can't write " + path_;
        return false;
      }
      writeHeader(0);
    }
    run_ = true;
    t_ = std::thread([this] {
      std::vector<float> buf(480 * 2);
      int64_t next = monoMs();
      while (run_) {
        render_(buf.data(), 480);
        if (f_) {
          std::vector<int16_t> s(buf.size());
          for (size_t i = 0; i < buf.size(); ++i) s[i] = (int16_t)std::lround(std::max(-1.0f, std::min(1.0f, buf[i])) * 32767);
          fwrite(s.data(), 2, s.size(), f_);
          frames_ += 480;
        }
        next += 10;
        int64_t wait = next - monoMs();
        if (wait > 0) sleepMs((int)wait);
      }
    });
    return true;
  }
  void stop() override {
    run_ = false;
    if (t_.joinable()) t_.join();
    if (f_) {
      writeHeader(frames_);
      fclose(f_);
      f_ = nullptr;
    }
  }
  int sampleRate() const override { return 48000; }
  std::string deviceName() const override { return "WAV file"; }

 private:
  void writeHeader(uint32_t frames) {
    fseek(f_, 0, SEEK_SET);
    uint32_t data = frames * 4, riff = 36 + data, fmtLen = 16, rate = 48000, byteRate = rate * 4;
    uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
    fwrite("RIFF", 1, 4, f_);
    fwrite(&riff, 4, 1, f_);
    fwrite("WAVEfmt ", 1, 8, f_);
    fwrite(&fmtLen, 4, 1, f_);
    fwrite(&pcm, 2, 1, f_);
    fwrite(&ch, 2, 1, f_);
    fwrite(&rate, 4, 1, f_);
    fwrite(&byteRate, 4, 1, f_);
    fwrite(&align, 2, 1, f_);
    fwrite(&bits, 2, 1, f_);
    fwrite("data", 1, 4, f_);
    fwrite(&data, 4, 1, f_);
    fseek(f_, 0, SEEK_END);
  }
  std::string path_;
  FILE* f_ = nullptr;
  uint32_t frames_ = 0;
  Render render_;
  std::thread t_;
  std::atomic<bool> run_{false};
};

void printStations(const std::vector<Station>& v) {
  for (auto& s : v)
    printf("%-40.40s | %-28.28s | %-24.24s | %-18s | %s%s\n", s.name.c_str(), s.location().c_str(), s.genre().c_str(),
           s.quality().c_str(), s.uuid.c_str(), s.isHdRadio() ? (" [" + s.hdChannel() + "]").c_str() : "");
}

}  // namespace

int main(int argc, char** argv) {
  platformInitNetworking();
  std::string cmd = argc > 1 ? argv[1] : "";
  if (cmd == "selftest") {
    bool audio = argc > 2 && std::string(argv[2]) == "--audio";
    bool ok = false;
    runSelfTest([](const std::string& l) { printf("%s\n", l.c_str()); fflush(stdout); }, ok, audio);
    return ok ? 0 : 1;
  }
  if (cmd == "inetlist") {
    bool ok = false;
    printf("%s", runInternetListTest(ok).c_str());
    return ok ? 0 : 1;
  }
  if (cmd == "inetscan" && argc > 2) {
    std::string dir = argv[2];
    makeDirs(dir);
    setInternetScanFolder(dir);
    std::string path = pathJoin(dir, "internet streams.json"), err;
    if (fileExists(path) && !catalogLoadChanges(path, err)) printf("%s\n", err.c_str());
    ScanOptions opt;
    opt.icecastList = !(argc > 3 && std::string(argv[3]) == "--no-icecast");
    ScanReport r;
    std::atomic<bool> cancel{false};
    printf("%zu internet-only stations on the list before.\n", catalogInternetCount());
    bool ok = scanInternetStreams(opt, r, cancel, [](const std::string& p) {
      printf("  %s\n", p.c_str());
      fflush(stdout);
    });
    printf("%s\n", r.summary().c_str());
    for (auto& id : r.movedIds) printf("  moved: %s -> %s\n", id.c_str(), catalogStreamUrl(id).c_str());
    for (auto& s : r.unanswered) printf("  no answer: %s\n", s.c_str());
    CatalogChangeCounts c = catalogChangeCounts();
    printf("%zu internet-only stations on the list after (%d added, %d moved in all; %d weather streams kept off).\n",
           catalogInternetCount(), c.found, c.moved, c.removed);
    if (!catalogSaveChanges(path, err)) printf("%s\n", err.c_str());
    return ok ? 0 : 1;
  }
  if (cmd == "oggwav" && argc > 3) {
    std::string data;
    if (!readFile(argv[2], data)) {
      printf("can't read %s\n", argv[2]);
      return 1;
    }
    size_t chunk = argc > 4 ? (size_t)std::max(1, atoi(argv[4])) : 4096;
    printf("Ogg holds: %s\n", oggCodecName((const uint8_t*)data.data(), std::min<size_t>(data.size(), 16384)).c_str());
    auto dec = createDecoder(Codec::Vorbis);
    std::string err;
    if (!dec->open(Codec::Vorbis, err)) {
      printf("open: %s\n", err.c_str());
      return 1;
    }
    std::vector<float> pcm;
    int rate = 0, ch = 0;
    OggWatcher watch;
    int64_t t0 = monoMs();
    for (size_t off = 0; off < data.size(); off += chunk) {
      size_t n = std::min(chunk, data.size() - off);
      watch.feed((const uint8_t*)data.data() + off, n);
      std::string t;
      if (watch.takeTitle(t)) printf("title: %s\n", t.c_str());
      if (!dec->feed((const uint8_t*)data.data() + off, n,
                     [&](const PcmBlock& b) {
                       rate = b.sampleRate;
                       ch = b.channels;
                       pcm.insert(pcm.end(), b.data, b.data + (size_t)b.frames * (size_t)b.channels);
                     },
                     err)) {
        printf("decode: %s\n", err.c_str());
        return 1;
      }
    }
    int64_t ms = monoMs() - t0;
    FILE* f = fopen(argv[3], "wb");
    if (!f || ch <= 0) {
      printf("nothing decoded\n");
      return 1;
    }
    uint32_t dataBytes = (uint32_t)(pcm.size() * 4);
    auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f);
    u32(36 + dataBytes);
    fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(3);  // float
    u16((uint16_t)ch);
    u32((uint32_t)rate);
    u32((uint32_t)(rate * ch * 4));
    u16((uint16_t)(ch * 4));
    u16(32);
    fwrite("data", 1, 4, f);
    u32(dataBytes);
    fwrite(pcm.data(), 4, pcm.size(), f);
    fclose(f);
    printf("%s: %zu frames, %d Hz, %d channels, decoded in %d ms\n", dec->formatName().c_str(), pcm.size() / (size_t)ch,
           rate, ch, (int)ms);
    // "record the stream as sent", starting a third of the way in: the file must start with the headers
    if (argc > 5) {
      OggRecordFilter rec;
      std::string out;
      size_t start = data.size() / 3;
      for (size_t off = 0; off < data.size(); off += chunk) {
        size_t n = std::min(chunk, data.size() - off);
        if (off <= start && start < off + n) rec.beginFile();
        rec.feed((const uint8_t*)data.data() + off, n, off + n > start ? &out : nullptr);
      }
      if (!writeFileAtomic(argv[5], out)) return 1;
      printf("recording from the middle: %zu bytes\n", out.size());
    }
    return 0;
  }
  if (cmd == "rectest" && argc > 2) {
    bool ok = false;
    printf("%s", runRecordingTest(argv[2], true, ok).c_str());
    return ok ? 0 : 1;
  }
  if (cmd == "search" && argc > 2) {
    Directory d;
    SearchQuery q;
    q.name = argv[2];
    if (argc > 3) q.countryCode = argv[3];
    q.limit = 20;
    std::vector<Station> v;
    std::string err;
    if (!d.search(q, v, err)) {
      printf("error: %s\n", err.c_str());
      return 1;
    }
    printStations(v);
    return 0;
  }
  if (cmd == "hd") {
    Directory d;
    SearchQuery q;
    q.hdRadioOnly = true;
    q.countryCode = "US";
    if (argc > 2) q.state = argv[2];
    q.limit = 30;
    std::vector<Station> v;
    std::string err;
    if (!d.search(q, v, err)) {
      printf("error: %s\n", err.c_str());
      return 1;
    }
    printStations(v);
    printf("%d stations\n", (int)v.size());
    return 0;
  }
  if (cmd == "play" && argc > 2) {
    std::string target = argv[2];
    int seconds = 20;
    std::string profile = kOriginalProfileId, wav;
    float reception = -1;
    int hd = 0;  // HD Radio sub-channel (2..8), as AppCore passes it for an "HD2" station
    std::string recDir;  // --record DIR: records from second 1 until 2 seconds before the end
    std::string name, tags;  // --name, --tags: for an address, the station's name and tags (a weather stream's backups)
    int recWhat = 0, recFormat = 0;
    bool recSplit = false;  // --record-split 1: a file for each song
    for (int i = 3; i + 1 < argc; i += 2) {
      std::string k = argv[i];
      if (k == "--seconds") seconds = atoi(argv[i + 1]);
      else if (k == "--profile") profile = argv[i + 1];
      else if (k == "--wav") wav = argv[i + 1];
      else if (k == "--reception") reception = (float)atof(argv[i + 1]);
      else if (k == "--hd") hd = atoi(argv[i + 1]);
      else if (k == "--record") recDir = argv[i + 1];
      else if (k == "--record-what") recWhat = atoi(argv[i + 1]);
      else if (k == "--record-format") recFormat = atoi(argv[i + 1]);
      else if (k == "--record-split") recSplit = atoi(argv[i + 1]) != 0;
      else if (k == "--name") name = argv[i + 1];
      else if (k == "--tags") tags = argv[i + 1];
    }
    Directory dir;
    Station st;
    if (target.find("://") != std::string::npos) {
      st.url = target;
      st.name = name.empty() ? "Test stream" : name;
      st.tags = tags;
    } else {
      std::vector<Station> v;
      std::string err;
      if (!dir.byUuids({target}, v, err) || v.empty()) {
        printf("station %s not found: %s\n", target.c_str(), err.c_str());
        return 1;
      }
      st = v[0];
    }
    printf("Playing %s (%s) %s\n", st.name.c_str(), st.quality().c_str(), st.playUrl().c_str());
    setAudioOutputFactoryForTesting([wav] { return std::unique_ptr<AudioOutput>(new WavOutput(wav)); });
    Player p(&dir);
    std::string err;
    if (!p.init(err)) {
      printf("init failed: %s\n", err.c_str());
      return 1;
    }
    DspSettings ds;
    ds.profileId = profile;
    if (reception >= 0) ds.adj.reception = reception;
    ds.hdChannel = hd;
    p.setDsp(ds);
    p.setVolume(1.0f);
    p.play(st);
    bool recStarted = false;
    for (int i = 0; i < seconds * 4; ++i) {
      sleepMs(250);
      if (!recDir.empty() && !recStarted && i == 4) {
        recStarted = true;
        RecordOptions o;
        o.what = (RecordWhat)recWhat;
        o.format = (RecordFormat)recFormat;
        o.folder = recDir;
        o.station = st.name;
        o.splitBySong = recSplit;
        o.baseName = recordingBaseName(st.name, unixSeconds(), recSplit ? 60 : 110);
        std::string e;
        if (p.startRecording(o, e)) printf("  recording started: %s\n", recordWhatTitle(o.what).c_str());
        else printf("  recording couldn't start: %s\n", e.c_str());
      }
      if (recStarted && i == seconds * 4 - 8) p.stopRecording();
      PlayerEvent e;
      while (p.popEvent(e)) {
        if (e.kind == PlayerEventKind::RecordingFinished)
          printf("  recording finished: %s, %.2f s, %lld bytes, %d files%s%s\n", e.recording.path.c_str(),
                 e.recording.seconds, (long long)e.recording.bytes, e.recording.files,
                 e.recording.error.empty() ? "" : ", error: ", e.recording.error.c_str());
        else if (e.kind == PlayerEventKind::BackupStream && e.text.empty())
          printf("  event: (said nothing) now %s\n", e.station.name.c_str());
        else
          printf("  event: %s\n", e.text.c_str());
      }
      if (p.recording() && i % 4 == 3) {
        RecordingStatus r = p.recordingStatus();
        printf("  recording %.2f s, %lld bytes", r.seconds, (long long)r.bytes);
        if (r.options.splitBySong) printf(", file %d: %s", r.files, r.song.c_str());
        printf("\n");
      }
      if (i % 4 == 3) {
        PlayerStatus s = p.status();
        printf("  %2ds %-12s buf %5d/%d ms  L %.2f R %.2f  %s | %s | %s\n", (i + 1) / 4, playStateName(s.state),
               s.bufferedMs, s.bufferTargetMs, s.levelL, s.levelR, s.streamInfo.c_str(), s.title.c_str(), s.message.c_str());
        fflush(stdout);
      }
    }
    p.shutdown();
    return 0;
  }
  printf("usage: wdcli selftest [--audio] | rectest DIR | search NAME [CC] | hd [STATE] | play URL|UUID [--seconds N] [--name NAME] [--tags TAGS] [--profile ID] [--reception R] [--hd N] [--wav FILE] [--record DIR --record-what 0-2 --record-format 0-2 --record-split 0|1]\n");
  return 2;
}
