// Headless self-test: directory, connections, decoders, radio sounds, audio device.
#include "selftest.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

#include "catalog.h"
#include "common.h"
#include "directory.h"
#include "frames.h"
#include "json.h"
#include "ogg_vorbis.h"
#include "platform.h"
#include "player.h"
#include "radio_dsp.h"
#include "recorder.h"
#include "stream.h"
#include "stream_scanner.h"

namespace wd {

extern const unsigned kOggTestClipBytes;  // core/ogg_test_clip.cpp
extern const char kOggTestClipBase64[];

namespace {
struct Report {
  std::string text;
  std::function<void(const std::string&)> progress;
  int failures = 0;
  void line(const std::string& s) {
    text += s + "\n";
    if (progress) progress(s);
    logf("selftest: %s", s.c_str());
  }
  void ok(const std::string& s) { line("[ok]   " + s); }
  void fail(const std::string& s) {
    ++failures;
    line("[FAIL] " + s);
  }
  void note(const std::string& s) { line("       " + s); }
};

// Connects to one station and decodes about `seconds` of audio.
void testStation(Report& r, const std::string& label, const Station& st, double seconds) {
  r.note(label + ": " + st.name + " (" + st.quality() + ") " + st.playUrl());
  std::atomic<bool> cancel{false};
  StreamSource src;
  std::string err;
  int64_t t0 = monoMs();
  if (!src.open(st.playUrl(), st.codec, &cancel, err)) {
    if (st.url != st.playUrl() && src.open(st.url, st.codec, &cancel, err)) {
      // ok with the listed address
    } else {
      r.fail(label + ": couldn't open: " + err);
      return;
    }
  }
  int64_t openMs = monoMs() - t0;
  auto dec = createDecoder(src.codec());
  if (!dec || !dec->open(src.codec(), err)) {
    r.fail(label + ": decoder couldn't start: " + err);
    return;
  }
  double decoded = 0;
  int rate = 0, ch = 0;
  float peak = 0;
  size_t bytes = 0;
  uint8_t buf[16384];
  int64_t deadline = monoMs() + (int64_t)(seconds * 1000) + 20000;
  while (decoded < seconds && monoMs() < deadline) {
    bool disc = false;
    int n = src.read(buf, sizeof buf, disc);
    if (n <= 0) {
      err = src.error();
      break;
    }
    bytes += (size_t)n;
    if (disc) dec->reset();
    std::string derr;
    bool ok = dec->feed(buf, (size_t)n,
                        [&](const PcmBlock& b) {
                          rate = b.sampleRate;
                          ch = b.channels;
                          decoded += (double)b.frames / std::max(1, b.sampleRate);
                          for (int i = 0; i < b.frames * b.channels; ++i) peak = std::max(peak, std::fabs(b.data[i]));
                        },
                        derr);
    if (!ok) {
      err = "decode error: " + derr;
      break;
    }
  }
  std::string title;
  src.takeTitle(title);
  std::string info = format("%s, %s, %d Hz, %d ch, %.1f s decoded from %d bytes, peak %.2f, opened in %d ms",
                            codecLabel(src.codec()), dec->formatName().c_str(), rate, ch, decoded,
                            (int)bytes, peak, (int)openMs);
  if (decoded >= seconds * 0.8 && peak > 0.001f) {
    r.ok(label + ": " + info + (src.isHls() ? ", HLS" : "") + (title.empty() ? "" : ", title \"" + title + "\""));
  } else {
    r.fail(label + ": " + info + (err.empty() ? "" : " - " + err));
  }
}
}  // namespace

namespace {

// Test sound for the recording checks: two tones with a little noise, half a second of digital silence and a
// quarter second too loud (it clips), `seconds` long.
std::vector<float> recordingTestSound(int rate, double seconds) {
  size_t frames = (size_t)(rate * seconds);
  std::vector<float> v(frames * 2);
  uint32_t seed = 7;
  const double pi = 3.14159265358979;
  for (size_t i = 0; i < frames; ++i) {
    double t = (double)i / rate;
    seed = seed * 1664525u + 1013904223u;
    float noise = ((seed >> 9) / 8388608.0f - 1.0f) * 0.02f;
    float l = 0.3f * (float)std::sin(2 * pi * 440 * t) + noise;
    float r = 0.25f * (float)std::sin(2 * pi * 660 * t) + l / 3;
    if (t >= 1.0 && t < 1.5) l = r = 0;
    if (t >= 2.0 && t < 2.25) {
      l = 1.4f * (float)std::sin(2 * pi * 110 * t);
      r = -l;
    }
    v[i * 2] = l;
    v[i * 2 + 1] = r;
  }
  return v;
}

std::string readHead(const std::string& path, size_t n) {
  std::string out;
  FILE* f = openFile(path, "rb");
  if (!f) return out;
  out.resize(n);
  out.resize(fread(&out[0], 1, n, f));
  fclose(f);
  return out;
}

int64_t fileSize(const std::string& path) {
  FILE* f = openFile(path, "rb");
  if (!f) return -1;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fclose(f);
  return n;
}

// Writes the test sound as WAV, FLAC and AAC (.m4a) into dir, then records through the Recording class as the
// player does. The files are removed afterwards unless keepFiles.
void testRecordings(Report& r, const std::string& dir, bool keepFiles) {
  if (!makeDirs(dir)) {
    r.fail("Recordings: couldn't make the folder " + dir);
    return;
  }
  std::vector<std::string> made;
  struct Case {
    const char* label;
    RecordFormat format;
    int rate, kbps;
    const char* magic;  // at the start of the file, or at offset 4 for .m4a
  };
  const Case cases[] = {
      {"wav-48k", RecordFormat::WAV, 48000, 0, "RIFF"},     {"flac-48k", RecordFormat::FLAC, 48000, 0, "fLaC"},
      {"flac-44k", RecordFormat::FLAC, 44100, 0, "fLaC"},   {"flac-37k", RecordFormat::FLAC, 37800, 0, "fLaC"},
      {"m4a-48k-192", RecordFormat::M4A, 48000, 192, "ftyp"}, {"m4a-44k-128", RecordFormat::M4A, 44100, 128, "ftyp"},
      {"m4a-32k-96", RecordFormat::M4A, 32000, 96, "ftyp"},
  };
  const double seconds = 5.0;
  int64_t wavSize = 0;
  for (const Case& c : cases) {
    std::unique_ptr<PcmFileWriter> w;
    if (c.format == RecordFormat::WAV) w = makeWavWriter();
    else if (c.format == RecordFormat::FLAC) w = makeFlacWriter("Self-test " + std::string(c.label), kAppName);
    else w = makeM4aWriter(c.kbps, "Self-test " + std::string(c.label), kAppName);
    std::string path = pathJoin(dir, std::string("test-") + c.label + w->extension());
    removeFile(path);
    std::vector<float> sound = recordingTestSound(c.rate, seconds);
    int frames = (int)(sound.size() / 2);
    std::string err;
    auto t0 = std::chrono::steady_clock::now();
    bool ok = w->open(path, c.rate, 2, err);
    for (int off = 0; ok && off < frames; off += 1000) ok = w->write(sound.data() + (size_t)off * 2, std::min(1000, frames - off), err);
    std::string cerr;
    bool closed = w->close(cerr);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (fileExists(path)) made.push_back(path);
    if (!ok || !closed) {
      r.fail(std::string("Recording as ") + c.label + ": " + (err.empty() ? cerr : err));
      continue;
    }
    int64_t size = fileSize(path);
    std::string head = readHead(path, 12);
    bool magicOk = c.format == RecordFormat::M4A ? head.size() >= 8 && head.compare(4, 4, c.magic) == 0
                                                 : head.compare(0, 4, c.magic) == 0;
    bool sizeOk = size == w->bytes();
    if (c.format == RecordFormat::WAV) {
      sizeOk = sizeOk && size == 44 + (int64_t)frames * 4;
      wavSize = size;
    } else if (c.format == RecordFormat::FLAC) {
      sizeOk = sizeOk && size > 1000 && size < (int64_t)(c.rate * seconds * 4);  // smaller than the WAV
    } else {
      double expect = c.kbps * 1000 / 8.0 * seconds;
      sizeOk = sizeOk && size > expect * 0.4 && size < expect * 1.6;
    }
    if (!magicOk || !sizeOk) {
      r.fail(format("Recording as %s: the file looks wrong (%lld bytes, starts \"%s\")", c.label, (long long)size,
                    cleanText(head.substr(0, 8)).c_str()));
      continue;
    }
    r.ok(format("Recording as %s: %s for %.0f seconds of sound, written in %.0f ms", c.label,
                sizeWords(size).c_str(), seconds, ms));
  }
  (void)wavSize;

  // The Recording class, the way the player uses it: sound handed over in small blocks, then finished.
  auto waitDone = [](Recording& rec) {
    for (int i = 0; i < 400 && !rec.done(); ++i) sleepMs(25);
    return rec.done();
  };
  {
    RecordOptions o;
    o.what = RecordWhat::WhatYouHear;
    o.format = RecordFormat::FLAC;
    o.folder = dir;
    o.baseName = "test-recording";
    o.station = "Self-test station";
    for (const char* ext : {".flac", " (2).flac"}) removeFile(pathJoin(dir, std::string("test-recording") + ext));
    std::vector<float> sound = recordingTestSound(48000, 3.0);
    RecordingStatus st1, st2;
    for (int round = 0; round < 2; ++round) {
      Recording rec(o, 48000);
      std::string err;
      if (!rec.start(err)) {
        r.fail("Recording: couldn't start: " + err);
        break;
      }
      for (size_t off = 0; off < sound.size() / 2; off += 512)
        rec.pushPcm(sound.data() + off * 2, (int)std::min<size_t>(512, sound.size() / 2 - off));
      rec.finish();
      if (!waitDone(rec)) {
        r.fail("Recording: the file wasn't finished within 10 seconds");
        break;
      }
      (round == 0 ? st1 : st2) = rec.status();
    }
    for (auto* st : {&st1, &st2})
      if (!st->path.empty()) made.push_back(st->path);
    if (st1.error.empty() && std::fabs(st1.seconds - 3.0) < 0.05 && fileExists(st1.path) &&
        fileNameOf(st1.path) == "test-recording.flac" && fileNameOf(st2.path) == "test-recording (2).flac")
      r.ok("Recording: 3 seconds handed over in blocks were saved, and a second recording got its own name (" +
           fileNameOf(st2.path) + ")");
    else
      r.fail(format("Recording: got %.2f s in \"%s\" then \"%s\" (%s)", st1.seconds, fileNameOf(st1.path).c_str(),
                    fileNameOf(st2.path).c_str(), st1.error.empty() ? "no error" : st1.error.c_str()));
  }
  {
    RecordOptions o;
    o.what = RecordWhat::StreamAsSent;
    o.folder = dir;
    o.baseName = "test-stream";
    removeFile(pathJoin(dir, "test-stream.mp3"));
    Recording rec(o, 48000);
    std::string err;
    std::string bytes(4000, '\x55');
    if (!rec.start(err)) {
      r.fail("Recording the stream: couldn't start: " + err);
    } else {
      for (int i = 0; i < 3; ++i) rec.pushBytes((const uint8_t*)bytes.data(), bytes.size(), Codec::MP3, 1.5);
      rec.finish();
      waitDone(rec);
      RecordingStatus st = rec.status();
      if (!st.path.empty()) made.push_back(st.path);
      if (st.error.empty() && fileNameOf(st.path) == "test-stream.mp3" && fileSize(st.path) == 12000 &&
          std::fabs(st.seconds - 4.5) < 0.01)
        r.ok("Recording the stream as sent: the bytes were saved unchanged as " + fileNameOf(st.path));
      else
        r.fail(format("Recording the stream as sent: \"%s\", %lld bytes, %.1f s (%s)", fileNameOf(st.path).c_str(),
                      (long long)fileSize(st.path), st.seconds, st.error.c_str()));
    }
  }
  {
    RecordOptions o;
    o.format = RecordFormat::WAV;
    o.folder = dir;
    o.baseName = "test-empty";
    Recording rec(o, 48000);
    std::string err;
    if (rec.start(err)) {
      rec.finish();
      waitDone(rec);
      RecordingStatus st = rec.status();
      if (st.path.empty() && !fileExists(pathJoin(dir, "test-empty.wav")) && !st.error.empty())
        r.ok("Recording with no sound leaves no empty file behind");
      else
        r.fail("Recording with no sound left \"" + st.path + "\"");
    } else {
      r.fail("Recording with no sound: couldn't start: " + err);
    }
  }
  // Split by song: a file for each song, in the recording's own folder, each starting where its song is heard
  std::vector<std::string> madeDirs;
  auto splitFiles = [&](const RecordingStatus& st, const std::vector<std::string>& names) {
    if (!st.folder.empty()) madeDirs.push_back(st.folder);
    for (auto& n : names) made.push_back(pathJoin(st.folder, n));
  };
  auto clearSplit = [&](const std::string& folder, const std::vector<std::string>& names) {  // a kept earlier run's
    for (auto& n : names) removeFile(pathJoin(pathJoin(dir, folder), n));
    removeEmptyFolder(pathJoin(dir, folder));
  };
  {
    std::vector<std::string> names = {"01 First Artist - First Song.wav", "02 Second Artist - Second Song (Radio Edit).wav",
                                      "03 Third Artist - Third Song.wav", "02 Second Artist - Second Song.wav"};
    clearSplit("test-split", names);
    RecordOptions o;
    o.what = RecordWhat::StationSound;
    o.format = RecordFormat::WAV;
    o.folder = dir;
    o.baseName = "test-split";
    o.station = "Self-test station";
    o.splitBySong = true;
    o.song = "First Artist - First Song";
    const int rate = 48000;
    std::vector<float> sound = recordingTestSound(rate, 11.0);
    Recording rec(o, rate);
    std::string err;
    if (!rec.start(err)) {
      r.fail("Recording split by song: couldn't start: " + err);
    } else {
      auto push = [&](double from, double to) {
        for (size_t f = (size_t)(from * rate), end = (size_t)(to * rate); f < end; f += 512)
          rec.pushPcm(sound.data() + f * 2, (int)std::min<size_t>(512, end - f));
      };
      push(0, 1);
      rec.songChange("Second Artist - Second Song", rate / 2);  // heard at 1.5 seconds
      push(1, 2);
      rec.songChange("Second Artist - Second Song (Radio Edit)", rate / 2);  // corrected a second later
      push(2, 9);
      rec.songChange("Third Artist - Third Song", 0);  // at 9 seconds
      push(9, 11);
      rec.finish();
      waitDone(rec);
      RecordingStatus st = rec.status();
      splitFiles(st, names);
      int64_t want[] = {44 + 72000 * 4, 44 + 360000 * 4, 44 + 96000 * 4};
      bool sizes = true;
      std::string got;
      for (int i = 0; i < 3; ++i) {
        int64_t size = fileSize(pathJoin(st.folder, names[(size_t)i]));
        got += format("%s%lld", i ? ", " : "", (long long)size);
        if (size != want[i]) sizes = false;
      }
      if (st.error.empty() && st.files == 3 && fileNameOf(st.folder) == "test-split" && sizes &&
          !fileExists(pathJoin(st.folder, names[3])) && std::fabs(st.seconds - 11.0) < 0.01)
        r.ok("Recording split by song: three songs in three files, each starting exactly where its song was heard, "
             "and a title corrected a second later went with its song");
      else
        r.fail(format("Recording split by song: %d files in \"%s\", sizes %s, %.2f s (%s)", st.files,
                      fileNameOf(st.folder).c_str(), got.c_str(), st.seconds, st.error.c_str()));
    }
  }
  {
    std::vector<std::string> names = {"01 New Song.wav", "01 Old Song.wav"};
    clearSplit("test-split-start", names);
    RecordOptions o;
    o.what = RecordWhat::WhatYouHear;
    o.format = RecordFormat::WAV;
    o.folder = dir;
    o.baseName = "test-split-start";
    o.splitBySong = true;
    o.song = "Old Song";
    std::vector<float> sound = recordingTestSound(48000, 6.0);
    Recording rec(o, 48000);
    std::string err;
    if (rec.start(err)) {
      rec.songChange("New Song", 0);  // a new song starts the moment the recording does
      for (size_t f = 0; f < sound.size() / 2; f += 512)
        rec.pushPcm(sound.data() + f * 2, (int)std::min<size_t>(512, sound.size() / 2 - f));
      rec.finish();
      waitDone(rec);
      RecordingStatus st = rec.status();
      splitFiles(st, names);
      if (st.error.empty() && st.files == 1 && fileSize(pathJoin(st.folder, names[0])) == 44 + 288000 * 4 &&
          !fileExists(pathJoin(st.folder, names[1])))
        r.ok("  A song starting with the recording takes the first file's place (no empty file is left)");
      else
        r.fail(format("  Split by song, a song at the start: %d files, \"%s\" %lld bytes", st.files,
                      names[0].c_str(), (long long)fileSize(pathJoin(st.folder, names[0]))));
    } else {
      r.fail("  Split by song, a song at the start: couldn't start: " + err);
    }
  }
  {  // started before the station's first title: the first file waits for it and is named after the song
    std::vector<std::string> names = {"01 First Song.wav", "01 Self-test station.wav", "02 First Song.wav",
                                      "01 Untitled Station.wav"};
    clearSplit("test-split-first", names);
    clearSplit("test-split-none", names);
    RecordOptions o;
    o.what = RecordWhat::WhatYouHear;
    o.format = RecordFormat::WAV;
    o.folder = dir;
    o.baseName = "test-split-first";
    o.station = "Self-test station";
    o.splitBySong = true;
    std::vector<float> sound = recordingTestSound(48000, 8.0);
    Recording rec(o, 48000);
    std::string err;
    RecordOptions o2 = o;
    o2.baseName = "test-split-none";
    o2.station = "Untitled Station";
    Recording rec2(o2, 48000);
    std::string err2;
    if (rec.start(err) && rec2.start(err2)) {
      rec.songChange("First Song", 72000);  // its title came with sound still waiting to be heard: 1.5 s
      int64_t pushed2 = 0;
      for (size_t f = 0; f < sound.size() / 2; f += 512) {
        int n = (int)std::min<size_t>(512, sound.size() / 2 - f);
        rec.pushPcm(sound.data() + f * 2, n);
        if (f + n <= 48000 * 3) {  // a station that sends no titles: about 3 s
          rec2.pushPcm(sound.data() + f * 2, n);
          pushed2 += n;
        }
      }
      rec.finish();
      rec2.finish();
      waitDone(rec);
      waitDone(rec2);
      RecordingStatus st = rec.status(), st2 = rec2.status();
      splitFiles(st, names);
      splitFiles(st2, names);
      if (st.error.empty() && st.files == 1 && fileSize(pathJoin(st.folder, names[0])) == 44 + 384000 * 4 &&
          !fileExists(pathJoin(st.folder, names[1])) && !fileExists(pathJoin(st.folder, names[2])) &&
          std::fabs(st.seconds - 8.0) < 0.01 && st2.error.empty() && st2.files == 1 &&
          fileSize(pathJoin(st2.folder, names[3])) == 44 + pushed2 * 4)
        r.ok("  Started before the station's first title: one file named after the song, the sound before its "
             "title included (with no titles, the station's name)");
      else
        r.fail(format("  Split by song, the first title: %d files, %.2f s, \"%s\" %lld bytes; with none: %d files, "
                      "%lld bytes (%s%s)", st.files, st.seconds, names[0].c_str(),
                      (long long)fileSize(pathJoin(st.folder, names[0])), st2.files,
                      (long long)fileSize(pathJoin(st2.folder, names[3])), st.error.c_str(), st2.error.c_str()));
    } else {
      r.fail("  Split by song, the first title: couldn't start: " + err + err2);
    }
  }
  {
    std::vector<std::string> names = {"01 Old Song.mp3", "02 New Song.mp3", "02 Jingle.mp3"};
    clearSplit("test-split-stream", names);
    RecordOptions o;
    o.what = RecordWhat::StreamAsSent;
    o.folder = dir;
    o.baseName = "test-split-stream";
    o.station = "Self-test station";
    o.splitBySong = true;
    Recording rec(o, 48000);
    std::string err;
    std::string a(3000, 'a'), b(5000, 'b'), c(2000, 'c');
    if (rec.start(err)) {
      rec.pushBytes((const uint8_t*)a.data(), 1000, Codec::MP3, 0.7);  // the first title comes a moment late
      rec.songChangeBytes("Old Song");  // it names the song already playing: the first file's name
      rec.pushBytes((const uint8_t*)a.data() + 1000, a.size() - 1000, Codec::MP3, 1.3);
      rec.songChangeBytes("Jingle");    // the station's jingle, then the song a second later
      rec.pushBytes((const uint8_t*)c.data(), c.size(), Codec::MP3, 1.0);
      rec.songChangeBytes("New Song");
      rec.pushBytes((const uint8_t*)b.data(), b.size(), Codec::MP3, 6.0);
      rec.finish();
      waitDone(rec);
      RecordingStatus st = rec.status();
      splitFiles(st, names);
      std::string f1, f2;
      readFile(pathJoin(st.folder, names[0]), f1);
      readFile(pathJoin(st.folder, names[1]), f2);
      if (st.error.empty() && st.files == 2 && f1 == a && f2 == c + b && !fileExists(pathJoin(st.folder, names[2])))
        r.ok("  The stream as sent, split by song: each song's bytes unchanged in its own file");
      else
        r.fail(format("  The stream as sent, split by song: %d files, %d and %d bytes (%s)", st.files, (int)f1.size(),
                      (int)f2.size(), st.error.c_str()));
    } else {
      r.fail("  The stream as sent, split by song: couldn't start: " + err);
    }
  }
  {  // where a song's file starts in an MP3 or AAC stream: on a whole frame
    std::string mp3(100, '\x55'), aac(50, '\x55');
    mp3.replace(10, 4, std::string("\xFF\xFB\x90\x00", 4));  // a lone frame header: no frame follows it
    for (int i = 0; i < 3; ++i) mp3 += std::string("\xFF\xFB\x90\x00", 4) + std::string(413, '\0');
    for (int i = 0; i < 3; ++i) aac += std::string("\xFF\xF1\x50\x80\x25\x9F\xFC", 7) + std::string(293, '\0');
    size_t m = firstFrameStart((const uint8_t*)mp3.data(), mp3.size(), Codec::MP3);
    size_t a = firstFrameStart((const uint8_t*)aac.data(), aac.size(), Codec::AAC);
    if (m == 100 && a == 50) r.ok("  A song's file in an MP3 or AAC stream starts on a whole frame");
    else r.fail(format("  Whole frames: MP3 at %d (not 100), AAC at %d (not 50)", (int)m, (int)a));
  }
  // words used in announcements
  std::string artist, title;
  splitSongTitle("Fats Waller - Ain't Misbehavin'", artist, title);
  bool words = durationWords(0) == "0 seconds" && durationWords(1) == "1 second" && durationWords(59.6) == "1 minute" &&
               durationWords(192) == "3 minutes 12 seconds" && durationWords(3723) == "1 hour 2 minutes" &&
               sizeWords(4500000) == "4.5 MB" && safeFileName("AC/DC: Live? <1>") == "AC-DC- Live 1" &&
               recordingBaseName("WiLD 94.1", 0).compare(0, 10, "WiLD 94.1 ") == 0 &&
               recordingBaseName(std::string(90, 'x'), 0, 60).size() == 60 + 17 &&
               songFileName(3, "AC/DC - Back In Black") == "03 AC-DC - Back In Black" &&
               songFileName(12, std::string(100, 'y')).size() == 3 + 80 && artist == "Fats Waller" &&
               title == "Ain't Misbehavin'";
  if (words) r.ok("Recording names and sentences are right");
  else
    r.fail("Recording names and sentences: \"" + durationWords(192) + "\", \"" + safeFileName("AC/DC: Live? <1>") +
           "\", \"" + songFileName(3, "AC/DC - Back In Black") + "\", \"" + artist + "\" / \"" + title + "\"");
  if (!keepFiles) {
    for (auto& p : made) removeFile(p);
    for (auto& d : madeDirs) removeEmptyFolder(d);
    removeEmptyFolder(dir);  // the self-test leaves nothing behind
  }
}

// ---- Ogg Vorbis: the app's own decoder, the same on Mac and Windows

std::string fromBase64(const char* s) {
  std::string out;
  uint32_t acc = 0;
  int bits = 0;
  for (; *s; ++s) {
    char c = *s;
    int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
          : c == '+' ? 62 : c == '/' ? 63 : -1;
    if (v < 0) continue;  // "=" and line breaks
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back((char)((acc >> bits) & 0xff));
    }
  }
  return out;
}

// One Ogg page around one whole packet (for the title test).
std::string oggTestPage(uint32_t serial, uint32_t seq, uint8_t flags, const std::string& packet) {
  std::string pg = "OggS";
  pg.push_back(0);
  pg.push_back((char)flags);
  pg.append(8, '\0');  // granule position
  for (uint32_t v : {serial, seq, 0u})
    for (int i = 0; i < 4; ++i) pg.push_back((char)((v >> (8 * i)) & 0xff));
  std::string lacing;
  size_t left = packet.size();
  while (left >= 255) {
    lacing.push_back((char)255);
    left -= 255;
  }
  lacing.push_back((char)left);
  pg.push_back((char)lacing.size());
  pg += lacing + packet;
  uint32_t crc = 0;
  for (unsigned char c : pg) {
    crc ^= (uint32_t)c << 24;
    for (int k = 0; k < 8; ++k) crc = (crc & 0x80000000u) ? (crc << 1) ^ 0x04c11db7u : (crc << 1);
  }
  for (int i = 0; i < 4; ++i) pg[22 + (size_t)i] = (char)((crc >> (8 * i)) & 0xff);
  return pg;
}

// Decodes Ogg bytes fed `chunk` bytes at a time: frames, and the sound.
int decodeOgg(const std::string& data, size_t chunk, std::vector<float>& pcm, int& rate, int& channels, std::string& err) {
  auto dec = createDecoder(Codec::Vorbis);
  pcm.clear();
  rate = channels = 0;
  if (!dec || !dec->open(Codec::Vorbis, err)) return -1;
  for (size_t off = 0; off < data.size(); off += chunk) {
    size_t n = std::min(chunk, data.size() - off);
    if (!dec->feed((const uint8_t*)data.data() + off, n,
                   [&](const PcmBlock& b) {
                     rate = b.sampleRate;
                     channels = b.channels;
                     pcm.insert(pcm.end(), b.data, b.data + (size_t)b.frames * (size_t)b.channels);
                   },
                   err))
      return -1;
  }
  return channels > 0 ? (int)(pcm.size() / (size_t)channels) : 0;
}

void testOggVorbis(Report& r) {
  std::string clip = fromBase64(kOggTestClipBase64), err;
  if (clip.size() != kOggTestClipBytes) {
    r.fail(format("Ogg Vorbis: the test sound is %d bytes, not %u", (int)clip.size(), kOggTestClipBytes));
    return;
  }
  std::string what = oggCodecName((const uint8_t*)clip.data(), clip.size());
  std::vector<float> pcm, pcm1;
  int rate = 0, ch = 0, rate1 = 0, ch1 = 0;
  int frames = decodeOgg(clip, 4096, pcm, rate, ch, err);
  int frames1 = decodeOgg(clip, 1, pcm1, rate1, ch1, err);  // the stream arriving a byte at a time
  // What the Mac's own Ogg decoder (Apple's) makes of the same bytes, at some places; the app's decoder starts
  // 128 frames earlier. Both channels carry the same sound (weather radio is mono).
  static const struct {
    int frame;
    float value;
  } expect[] = {{1128, 0.020649f}, {5000, 0.085653f}, {12345, 0.009168f}, {20000, -0.005964f},
                {33333, 0.175840f}, {40000, 0.087472f}, {47000, 0.119763f}, {58780, 0.000188f}};
  double worst = 0;
  bool sizeOk = frames == 58880 && rate == 44100 && ch == 2;
  if (sizeOk)
    for (auto& e : expect)
      for (int c = 0; c < 2; ++c)
        worst = std::max(worst, (double)std::fabs(pcm[(size_t)e.frame * 2 + (size_t)c] - e.value));
  double sum = 0;
  for (size_t i = sizeOk ? 256 : 0; i < pcm.size(); ++i) sum += (double)pcm[i] * pcm[i];
  double rms = pcm.size() > 256 ? std::sqrt(sum / (double)(pcm.size() - 256)) : 0;
  bool same = frames1 == frames && pcm1 == pcm;
  if (what == "vorbis" && sizeOk && worst < 1e-4 && std::fabs(rms - 0.140329) < 0.0002 && same)
    r.ok(format("Ogg Vorbis decoding: %.2f s of a weather radio stream, matching what the Mac's own Ogg decoder makes "
                "of it, however the bytes arrive",
                frames / 44100.0));
  else
    r.fail(format("Ogg Vorbis decoding: \"%s\", %d frames at %d Hz, %d channels, off by %.6f, level %.6f, %s",
                  what.c_str(), frames, rate, ch, worst, rms, same ? "the same a byte at a time" :
                  format("%d frames a byte at a time", frames1).c_str()));
  // "Record the stream as sent", started in the middle: the file starts with the stream's headers, then whole pages
  {
    OggRecordFilter rec;
    std::string out;
    const size_t chunk = 1000, start = 10000;
    for (size_t off = 0; off < clip.size(); off += chunk) {
      size_t n = std::min(chunk, clip.size() - off);
      bool take = off + n > start;
      if (take && off <= start) rec.beginFile();
      rec.feed((const uint8_t*)clip.data() + off, n, take ? &out : nullptr);
    }
    std::vector<float> part;
    int pr = 0, pc = 0;
    int pf = decodeOgg(out, 4096, part, pr, pc, err);
    bool headers = out.size() > 4054 && out.compare(0, 4054, clip, 0, 4054) == 0;
    if (headers && pf > 20000 && pf < frames && out.compare(4054, 4, "OggS") == 0)
      r.ok(format("  A recording of an Ogg stream started in the middle starts with its headers and plays (%.2f s)",
                  pf / 44100.0));
    else
      r.fail(format("  Ogg recording started in the middle: %d bytes, headers %s, %d frames", (int)out.size(),
                    headers ? "first" : "MISSING", pf));
  }
  // Split by song: an Ogg station sends each song as a stream of its own; the next song's file starts with its
  // first page, so each file starts with its own headers and plays.
  {
    std::string twice = clip + clip, out;
    OggRecordFilter rec;
    size_t splitAt = std::string::npos;
    rec.beginFile();
    for (size_t off = 0; off < twice.size(); off += 1000) {
      size_t n = std::min<size_t>(1000, twice.size() - off), at = std::string::npos;
      if (off == 5000) rec.beginNextFile(true);  // the next song's title came
      rec.feed((const uint8_t*)twice.data() + off, n, &out, &at);  // out holds all of it: at is where in all of it
      if (at != std::string::npos && splitAt == std::string::npos) splitAt = at;
    }
    std::vector<float> a, b;
    int ar = 0, ac = 0, br = 0, bc = 0;
    int af = splitAt < out.size() ? decodeOgg(out.substr(0, splitAt), 4096, a, ar, ac, err) : 0;
    int bf = splitAt < out.size() ? decodeOgg(out.substr(splitAt), 4096, b, br, bc, err) : 0;
    // A recording started in the middle of a song, in the part where the next song begins (the player drops what
    // comes before the next song's first page, so the file holds one stream that plays whole).
    OggRecordFilter late;
    std::string lateOut;
    size_t lateAt = std::string::npos;
    late.feed((const uint8_t*)twice.data(), 9000, nullptr);  // heard before Record was pressed
    late.beginFile();
    late.beginNextFile(true);
    late.feed((const uint8_t*)twice.data() + 9000, twice.size() - 9000, &lateOut, &lateAt);
    std::vector<float> c;
    int cr = 0, cc = 0;
    int cf = lateAt < lateOut.size() ? decodeOgg(lateOut.substr(lateAt), 4096, c, cr, cc, err) : 0;
    bool lateOk = lateAt != std::string::npos && lateOut.substr(lateAt) == clip && cf == frames;
    if (splitAt == clip.size() && out == twice && af == frames && bf == frames && lateOk)
      r.ok("  An Ogg recording split by song starts the next song's file with its own first page, and both play");
    else
      r.fail(format("  Ogg split by song: at %d (not %d), %d and %d frames; started late: at %d, %d frames",
                    (int)splitAt, (int)clip.size(), af, bf, (int)lateAt, cf));
  }
  // Song titles: in the comment header Icecast sends with each song
  {
    std::string id = clip.substr(27 + 1, 30);  // the identification packet (the first page's one segment)
    std::string comment = std::string("\x03vorbis", 7);
    auto le = [](uint32_t v) {
      std::string s;
      for (int i = 0; i < 4; ++i) s.push_back((char)((v >> (8 * i)) & 0xff));
      return s;
    };
    std::string vendor = "test", a = "ARTIST=Fats Waller", t = "TITLE=Ain't Misbehavin'";
    comment += le((uint32_t)vendor.size()) + vendor + le(2) + le((uint32_t)a.size()) + a + le((uint32_t)t.size()) + t;
    comment.push_back(1);
    std::string bytes = oggTestPage(77, 0, 2, id) + oggTestPage(77, 1, 0, comment);
    OggWatcher w;
    std::string title;
    for (size_t i = 0; i < bytes.size(); i += 7) w.feed((const uint8_t*)bytes.data() + i, std::min<size_t>(7, bytes.size() - i));
    bool got = w.takeTitle(title);
    std::string opusPage = oggTestPage(5, 0, 2, std::string("OpusHead\x01\x02", 10));
    std::string opus = oggCodecName((const uint8_t*)opusPage.data(), opusPage.size());
    if (got && title == "Fats Waller - Ain't Misbehavin'" && !w.takeTitle(title) && opus == "opus")
      r.ok("  Ogg song titles are read, and an Ogg stream with Opus in it is told apart");
    else
      r.fail("  Ogg song title: \"" + title + "\", Opus told as \"" + opus + "\"");
  }
}

void testAddresses(Report& r) {
  struct Case {
    const char* typed;
    const char* want;  // "" = refused
  };
  const Case cases[] = {
      {"  radio.example.com:8000/live  ", "http://radio.example.com:8000/live"},
      {"\"https://radio.example.com/stream.mp3\"", "https://radio.example.com/stream.mp3"},
      {"<http://1.2.3.4:8000/;>", "http://1.2.3.4:8000/;"},
      {"ICY://radio.example.com:8010", "http://radio.example.com:8010"},
      {"HTTP://Radio.Example.com/My Stream", "http://Radio.Example.com/My%20Stream"},
      {"ftp://radio.example.com/a.mp3", ""},
      {"", ""},
      {"http://", ""},
      {"my favorite station", ""},
  };
  int bad = 0;
  for (auto& c : cases) {
    std::string url, err;
    bool ok = normalizeStreamAddress(c.typed, url, err);
    bool good = *c.want ? (ok && url == c.want) : (!ok && !err.empty());
    if (!good) {
      ++bad;
      r.fail(format("Stream address \"%s\": got \"%s\" (%s)", c.typed, url.c_str(), err.c_str()));
    }
  }
  if (!bad) r.ok(format("Stream addresses typed by hand: all %d examples come out right", (int)(sizeof cases / sizeof cases[0])));
}


// The internet-only list and its scanner, offline: names, genres, the sources' answers (canned), and the
// list's changes (added, moved, taken off, put back, saved and read back) on a test list of this thread's own.
void testInternetList(Report& r) {
  int bad = 0;
  auto fail = [&](const std::string& what) {
    ++bad;
    r.fail(what);
  };
  if (icecastNameKey("Groove Salad") != "933c81339cd6")
    fail("Icecast name key for \"Groove Salad\": got " + icecastNameKey("Groove Salad"));
  struct Look {
    const char *name, *genre;
    bool want;
  };
  const Look looks[] = {
      {"Groove Salad", "ambient", true},       {"Kiss Radio", "pop", true},
      {"Wild Hits", "", true},                 {"KISS", "", false},
      {"WLLD-FM", "", false},                  {"Lounge FM", "", false},
      {"Radio 101.5", "", false},              {"Chicago Police Scanner", "", false},
      {"Metro Fire Dispatch", "", false},      {"This is my server name", "", false},
      {"Night Drive", "scanner", false},
  };
  for (auto& l : looks)
    if (looksInternetOnly(l.name, l.genre) != l.want)
      fail(format("Internet-only name \"%s\": got %s", l.name, l.want ? "no" : "yes"));
  struct Tags {
    std::vector<std::string> words;
    bool freeText;
    const char* want;
  };
  const Tags tags[] = {
      {{"80er", "Rock"}, false, "80s,rock"},
      {{"Hip-Hop"}, false, "hip hop"},
      {{"Best of Rock and Pop music 24/7"}, true, "rock,pop"},
  };
  for (auto& t : tags) {
    std::string got = genreTags(t.words, t.freeText);
    if (got != t.want) fail("Genre words \"" + join(t.words, ", ") + "\": got \"" + got + "\", want \"" + t.want + "\"");
  }

  // The sources' answers
  std::vector<LautfmStation> ls;
  bool okL = parseLautfmStations(
      R"([{"name":"80er","display_name":"80er Hits","stream_url":"https://80er.stream.laut.fm/80er",)"
      R"("page_url":"https://laut.fm/80er","images":{"station_120x120":"https://assets.laut.fm/a.png"},)"
      R"("location":"Berlin","genres":["80er","Pop"],"active":true},)"
      R"({"name":"Bad Name!","stream_url":"https://x.stream.laut.fm/x"},)"
      R"({"name":"quiet","stream_url":"https://quiet.stream.laut.fm/quiet","active":false}])",
      ls);
  if (!okL || ls.size() != 2 || ls[0].name != "80er" || ls[0].title != "80er Hits" ||
      ls[0].url != "https://80er.stream.laut.fm/80er" || ls[0].genres.size() != 2 || !ls[0].active || ls[1].active)
    fail(format("laut.fm station list: %d stations read", (int)ls.size()));
  std::map<std::string, int> listeners;
  if (!parseLautfmListeners(R"({"80er":120,"quiet":0,"BAD!":5})", listeners) || listeners.size() != 2 ||
      listeners["80er"] != 120)
    fail(format("laut.fm listener counts: %d read", (int)listeners.size()));
  std::vector<SomaChannel> soma;
  bool okS = parseSomaChannels(
      R"({"channels":[{"id":"groovesalad","title":"Groove Salad","genre":"ambient|electronic",)"
      R"("image":"https://api.somafm.com/img/groovesalad120.png","description":"A nicely chilled plate",)"
      R"("listeners":"1500","playlists":[)"
      R"({"url":"https://api.somafm.com/groovesalad130.pls","format":"aac","quality":"highest"},)"
      R"({"url":"https://api.somafm.com/groovesalad256.pls","format":"mp3","quality":"highest"},)"
      R"({"url":"https://api.somafm.com/groovesalad.pls","format":"mp3","quality":"high"}]},)"
      R"({"id":"nolists","title":"No Lists","playlists":[]}]})",
      soma);
  if (!okS || soma.size() != 1 || soma[0].listeners != 1500 || soma[0].playlists.size() != 3 ||
      soma[0].playlists[0] != "https://api.somafm.com/groovesalad256.pls" ||
      soma[0].playlists[2] != "https://api.somafm.com/groovesalad130.pls")
    fail(format("SomaFM channel list: %d channels read", (int)soma.size()));
  std::vector<IcecastEntry> ice;
  bool okI = parseIcecastDirectory(
      "<directory><entry><server_name>Groove  Station &amp; Friends</server_name>"
      "<listen_url>http://ice.example.com:8000/groove</listen_url><server_type>audio/mpeg</server_type>"
      "<bitrate>128</bitrate><genre>chillout lounge</genre></entry>"
      "<entry><server_name></server_name><listen_url>http://x.example.com/</listen_url></entry>"
      "<entry><server_name>Bad</server_name><listen_url>ftp://x.example.com/</listen_url></entry>"
      "<entry><server_name>Weather</server_name><listen_url>https://wxradio.org/IL-Chicago-KEC49</listen_url></entry>"
      // weather radio under other names: weatherUSA's server, a volunteer's server (an NWR call sign)
      "<entry><server_name>HotwX</server_name><listen_url>http://radio.weatherusa.net:80/NWR/KXI87.mp3</listen_url>"
      "<server_type>audio/mpeg</server_type><genre>various</genre></entry>"
      "<entry><server_name>Unspecified</server_name><listen_url>http://bemidjiwx.org:8000/KEC65</listen_url>"
      "<server_type>audio/mpeg</server_type></entry>"
      "<entry><server_name>Hersey</server_name><listen_url>https://noaaradio.example.com/MI-WolfLake-WNG672-alt1"
      "</listen_url><server_type>audio/mpeg</server_type></entry>"
      // ...but "wow64" is no call sign: a station made for the internet
      "<entry><server_name>Wow Hits</server_name><listen_url>http://ice.example.com/wow64</listen_url>"
      "<server_type>audio/mpeg</server_type></entry>"
      "</directory>",
      ice);
  if (!okI || ice.size() != 2 || ice[0].name != "Groove Station & Friends" || ice[0].bitrate != 128 ||
      ice[0].type != "audio/mpeg" || ice[1].name != "Wow Hits")
    fail(format("Icecast directory list: %d streams read%s", (int)ice.size(),
                ice.empty() ? "" : (", the first \"" + ice[0].name + "\"").c_str()));
  std::string codec, perr;
  int br = 0;
  std::atomic<bool> never{false};
  // (made-up servers under the .example name, which never answers: a mistake here can't reach a real one)
  for (const char* wx : {"https://wxradio.example/IL-Chicago-KEC49", "https://wxr.gwes-cdn.example/KDO89-Alt2",
                         "https://radio.weatherusa.example/NWR/KIG86.mp3", "https://wxr.bemidji.example/WXM99",
                         "http://streams.example:8000/wng589.mp3", "https://wx.example/WZ2531"})
    if (probeStream(wx, codec, br, perr, &never))
      fail(std::string("A weather radio stream was tried by the scanner: ") + wx);

  // The list's changes, on a test list of this thread's own (the app's real one is untouched)
  {
    CatalogTestScope scope;
    size_t before = catalogInternetCount();
    std::vector<InternetStream> streams = catalogInternetStreams();
    CatalogAddition a;
    a.id = "lautfm-bbrselftest";
    a.name = "Self-Test Station";
    a.url = "https://bbrselftest.stream.laut.fm/bbrselftest";
    a.tags = "pop";
    a.search = "self-test station";
    a.rank = 5;
    catalogAdd(a);
    Station st;
    if (!catalogKnowsId(a.id) || !catalogStation(std::string(kCatalogUuidPrefix) + a.id, st) || st.url != a.url ||
        st.name != a.name || catalogInternetCount() != before + 1)
      fail("Adding a station to the internet list");
    const std::string moved = "https://bbrselftest.stream.laut.fm/moved";
    catalogMove(a.id, moved);
    if (catalogStreamUrl(a.id) != moved) fail("Moving an added station: got " + catalogStreamUrl(a.id));
    catalogRemove(a.id);
    if (!catalogIsRemoved(a.id) || catalogInternetCount() != before) fail("Taking an added station off the list");
    catalogRestore(a.id);
    if (catalogIsRemoved(a.id) || catalogInternetCount() != before + 1) fail("Putting a station back on the list");
    std::string listedId, listedMove = "https://example.com/bbr-self-test";
    if (!streams.empty()) {
      listedId = streams.front().id;
      catalogMove(listedId, listedMove);
      bool movedOk = catalogStreamUrl(listedId) == listedMove;
      catalogRemove(listedId);  // off the list: no address to play any more
      if (!movedOk || !catalogIsRemoved(listedId) || !catalogStreamUrl(listedId).empty() ||
          catalogInternetCount() != before)
        fail("Moving and taking off a listed station (" + listedId + ")");
    }
    {
      ScanReport rep;
      rep.checked = 1200;
      rep.offAir = 2;
      std::string sum = rep.summary();
      if (sum.find("2 that weren't on the air this time stay on the list") == std::string::npos ||
          sum.find("all still streaming") != std::string::npos)
        fail("The scan's report of stations not on the air: " + sum);
    }
    makeDirs(platformAppDataDir());
    std::string path = pathJoin(platformAppDataDir(), "Self-test internet streams.json"), err;
    if (!catalogSaveChanges(path, err)) {
      fail("Saving the internet list's changes: " + err);
    } else {
      catalogForgetChanges();
      bool forgot = !catalogKnowsId(a.id) && (listedId.empty() || !catalogIsRemoved(listedId));
      bool loaded = catalogLoadChanges(path, err);
      bool listedBack = listedId.empty() || catalogIsRemoved(listedId);
      if (!listedId.empty()) {
        catalogRestore(listedId);  // put back, it has the address it moved to
        listedBack = listedBack && catalogStreamUrl(listedId) == listedMove;
      }
      bool back = catalogKnowsId(a.id) && catalogStreamUrl(a.id) == moved && !catalogIsRemoved(a.id) && listedBack;
      if (!forgot || !loaded || !back)
        fail(format("Reading the internet list's changes back: forgot %s, read %s, all back %s %s",
                    forgot ? "yes" : "no", loaded ? "yes" : "no", back ? "yes" : "no", err.c_str()));
    }
    removeFile(path);
    removeFile(path + ".damaged");
  }
  // Nothing comes off the list for being down: stations an earlier version took off go back on it, except weather
  // radio found among the internet streams (it has its own list)
  {
    CatalogTestScope scope;
    std::vector<InternetStream> streams = catalogInternetStreams();
    if (streams.size() > 2) {
      size_t before = catalogInternetCount();
      std::string backId = streams[1].id, wxId = streams[2].id, wxUrl = streams[2].url;
      catalogRemove(backId);
      catalogRemove(wxId);
      int back = catalogRestoreRemoved([&](const std::string& url) { return url == wxUrl; });
      if (back != 1 || catalogIsRemoved(backId) || !catalogIsRemoved(wxId) || catalogInternetCount() != before - 1)
        fail(format("Putting back stations taken off the list before: %d back, %s back, the weather one %s", back,
                    backId.c_str(), catalogIsRemoved(wxId) ? "kept off" : "back too"));
    }
  }
  if (!bad)
    r.ok(format("Internet list: names, genres, laut.fm, SomaFM and Icecast answers, and adding, moving, keeping "
                "stations that are down, putting back ones taken off before, and saving all check out (%d "
                "internet-only stations on the list)",
                (int)catalogInternetCount()));
}

// NOAA Weather Radio backups: a weather stream's backups are the other streams of its own transmitter, never
// another transmitter's; one with no backup never switches.
void testWeatherBackups(Report& r) {
  int bad = 0;
  auto fail = [&](const std::string& what) {
    ++bad;
    r.fail(what);
  };
  struct NameTest {
    const char *name, *tags, *want;
  };
  const NameTest names[] = {
      {"NOAA Weather Radio KIH35, Pittsburgh, 162.550 MHz (weatherUSA stream)", "weather radio,weather", "KIH35"},
      {"KIH35 162.55 - NOAA Weatherradio - Pittsburgh, Pennsylvania", "noaa weather radio", "KIH35"},
      {"NOAA Weather Radio WZ2531, Hialeah, 162.500 MHz (Spanish)", "weather radio", "WZ2531"},
      {"NOAA Marine Weather Radio wng634, Mobile Bay", "", "WNG634"},
      {"Wow Hits 64", "pop", ""},                         // not weather radio
      {"KEC49 and WXJ76 weather", "weather", ""},         // two transmitters: neither
      {"WXYZ 101.1 Weather Channel", "news", ""},         // no NOAA Weather Radio call sign
  };
  for (auto& t : names) {
    Station s;
    s.name = t.name;
    s.tags = t.tags;
    std::string got = weatherTransmitterOf(s);
    if (got != t.want)
      fail(std::string("Weather transmitter of \"") + t.name + "\": got \"" + got + "\", want \"" + t.want + "\"");
  }
  // Turns, on made-up streams (under .example, which never answers)
  auto mk = [](const std::string& id, const std::string& name) {
    Station s;
    s.uuid = std::string(kCatalogUuidPrefix) + id;
    s.name = name;
    s.tags = "weather radio";
    s.url = "https://wx.example/" + id;
    return s;
  };
  Station a = mk("wxA", "NOAA Weather Radio KEC49, Chicago, 162.550 MHz");
  Station b = mk("wxB", "NOAA Weather Radio KEC49, Chicago, 162.550 MHz (GWES stream)");
  Station c = mk("wxC", "NOAA Weather Radio KEC49, Chicago, 162.550 MHz (weatherUSA stream)");
  Station other = mk("wxD", "NOAA Weather Radio WXJ76, Joliet, 162.475 MHz");  // another transmitter, another area
  WeatherBackups ring(a, {a, other, b, c});
  Station n;
  bool count = ring.count() == 3 && ring.any();
  bool round1 = ring.next(a, n) && n.uuid == b.uuid && ring.next(b, n) && n.uuid == c.uuid && !ring.next(c, n);
  bool round2 = ring.next(c, n) && n.uuid == a.uuid && ring.next(a, n) && n.uuid == b.uuid && !ring.next(b, n);
  ring.playedWell(c);
  bool fromPlaying = ring.next(c, n) && n.uuid == a.uuid;
  WeatherBackups lone(other, {other});
  bool none = !lone.any() && !lone.next(other, n);
  Station pop;
  pop.uuid = "bbr-somafm-groovesalad";
  pop.name = "Groove Salad";
  pop.url = "https://ice.example/groovesalad";
  WeatherBackups notWeather(pop, {a, b});
  bool notWx = !notWeather.any();
  if (!count || !round1 || !round2 || !fromPlaying || !none || !notWx)
    fail(format("Weather backups in turn: three streams %s, first round %s, second round %s, after one played %s, "
                "with no backup %s, not weather radio %s",
                count ? "ok" : "wrong", round1 ? "ok" : "wrong", round2 ? "ok" : "wrong", fromPlaying ? "ok" : "wrong",
                none ? "ok" : "wrong", notWx ? "ok" : "wrong"));
  // The list: every weather stream names its transmitter; backups are only that transmitter's streams
  SearchQuery q;
  q.tag = "weather radio";
  std::vector<Station> wx = catalogSearch(q);
  std::map<std::string, int> perCall;
  int nameless = 0;
  for (auto& s : wx) {
    std::string call = weatherTransmitterOf(s);
    if (call.empty()) ++nameless;
    else ++perCall[call];
  }
  if (nameless) fail(format("%d weather streams on the list name no transmitter", nameless));
  int withBackup = 0, single = 0, wrong = 0;
  for (auto& s : wx) {
    std::string call = weatherTransmitterOf(s);
    if (call.empty()) continue;
    WeatherBackups wb(s);
    if ((int)wb.count() != perCall[call]) ++wrong;
    Station cur = s, got;
    for (size_t k = 1; k < wb.count(); ++k) {
      if (!wb.next(cur, got) || weatherTransmitterOf(got) != call || got.key() == s.key()) ++wrong;
      cur = got;
    }
    if (wb.any() && wb.next(cur, got)) ++wrong;  // every one tried: the round ends
    if (wb.any()) ++withBackup;
    else ++single;
  }
  if (wrong) fail(format("Weather backups on the list: %d streams' backups weren't their own transmitter's", wrong));
  if (perCall["KIH35"] < 2 || perCall["WXM42"] < 2 || single == 0)
    fail(format("Weather backups on the list: Pittsburgh KIH35 has %d streams, Hagerstown WXM42 %d, and %d streams "
                "have no backup", perCall["KIH35"], perCall["WXM42"], single));
  if (!bad)
    r.ok(format("Weather radio backups: %d streams of %d transmitters; %d streams have a backup stream of the same "
                "transmitter, %d have none and never switch",
                (int)wx.size(), (int)perCall.size(), withBackup, single));
}

}  // namespace

std::string runInternetListTest(bool& ok) {
  Report r;
  testInternetList(r);
  testWeatherBackups(r);
  ok = r.failures == 0;
  return r.text;
}

std::string runRecordingTest(const std::string& dir, bool keepFiles, bool& ok) {
  Report r;
  testRecordings(r, dir, keepFiles);
  testAddresses(r);
  ok = r.failures == 0;
  return r.text;
}

std::string runSelfTest(const std::function<void(const std::string&)>& progress, bool& okOut, bool withAudioDevice) {
  Report r;
  r.progress = progress;
  r.line(std::string(kAppName) + " " + kAppVersion + " self-test on " + platformName() + ", " + isoDate(unixSeconds()));
  platformInitNetworking();
  r.note("App data folder: " + platformAppDataDir());
  r.note("Region: " + (platformCountryCode().empty() ? std::string("(unknown)") : platformCountryCode()));

  // 1. Directory over https
  Directory dir;
  std::vector<Facet> countries;
  std::string err;
  if (dir.countries(countries, err))
    r.ok(format("Station directory (https): %d countries, server %s", (int)countries.size(), dir.serverName().c_str()));
  else
    r.fail("Station directory: " + err);

  // 1b. The app's own station list (stations Radio Browser lacks: iHeartRadio, NOAA Weather Radio)
  {
    {
      CatalogTestScope asBuilt;  // the list as built into the app, without the scanner's changes
      size_t n = catalogSize();
      SearchQuery all;
      all.playableOnly = false;
      all.limit = 1000000;
      std::vector<Station> every = catalogSearch(all);  // mixed lists leave out internet stations Radio Browser has
      SearchQuery inet = all;
      inet.internetOnly = true;
      std::vector<Station> internet = catalogSearch(inet);  // the Internet Radio page shows every one
      std::vector<std::string> names;
      std::set<std::string> ids;
      int us = 0;
      for (auto* list : {&every, &internet})
        for (auto& st : *list) {
          if (!ids.insert(st.uuid).second) continue;  // on both
          names.push_back(toLower(st.name));
          if (st.countryCode == "US") ++us;
        }
      std::sort(names.begin(), names.end());
      auto dup = std::adjacent_find(names.begin(), names.end());
      bool uniqueNames = dup == names.end();
      if (n > 0 && (int)n == kStationCatalogCount && ids.size() == n && uniqueNames)
        r.ok(format("The app's own station list: %d stations (list of %s), %d in the United States and %d "
                    "internet-only, each with its own name",
                    (int)n, kStationCatalogDate, us, (int)internet.size()));
      else
        r.fail(format("The app's own station list: %d stations read of %d, %d found, names %s", (int)n,
                      kStationCatalogCount, (int)ids.size(),
                      uniqueNames ? "unique" : ("NOT unique (\"" + *dup + "\" twice)").c_str()));
    }
    SearchQuery fl;
    fl.countryCode = "US";
    fl.state = "FL";
    size_t florida = catalogSearch(fl).size();
    SearchQuery wild;
    wild.name = "wild 94.1";
    wild.countryCode = "US";
    std::vector<Station> w = catalogSearch(wild);
    const Station* wlld = nullptr;
    for (auto& st : w)
      if (icontains(st.name, "WLLD") || icontains(st.name, "Tampa")) wlld = &st;
    SearchQuery wx;
    wx.tag = "weather radio";
    size_t weather = catalogSearch(wx).size();
    if (florida >= 100 && wlld && weather >= 50)
      r.ok(format("  %d Florida stations, WiLD 94.1 Tampa among them, and %d NOAA weather streams", (int)florida,
                  (int)weather));
    else
      r.fail(format("  Florida stations %d, WiLD 94.1 %s, NOAA weather streams %d", (int)florida,
                    wlld ? "found" : "NOT FOUND", (int)weather));
    std::vector<Station> merged;
    bool more = false;
    if (dir.search(wild, merged, err, &more)) {
      bool inMerged = false;
      for (auto& st : merged)
        if (wlld && st.uuid == wlld->uuid) inMerged = true;
      if (inMerged)
        r.ok("  Search finds WiLD 94.1 together with the directory's stations");
      else
        r.fail("  Search for wild 94.1 didn't bring up the app's own WiLD 94.1");
    }
    if (wlld) {
      Report sub;
      sub.progress = progress;
      testStation(sub, "Station from the app's own list", *wlld, 4.0);
      r.text += sub.text;
      r.failures += sub.failures;
    }
  }

  // 2. Pick test stations from the most played ones.
  std::vector<Station> top;
  {
    HttpRequest req;
    req.url = "https://" + dir.serverName() + "/json/stations/search?order=clickcount&reverse=true&limit=300&hidebroken=true";
    std::string body;
    if (httpFetch(req, body, err)) {
      Json j = Json::parse(body);
      for (auto& e : j.elements()) top.push_back(Station::fromDirectoryJson(e));
      r.ok(format("Fetched %d popular stations", (int)top.size()));
    } else {
      r.fail("Couldn't fetch popular stations: " + err);
    }
  }
  auto pick = [&](const std::function<bool(const Station&)>& f) -> const Station* {
    for (auto& s : top)
      if (f(s)) return &s;
    return nullptr;
  };
  struct Case {
    const char* label;
    std::function<bool(const Station&)> f;
  };
  std::vector<Case> cases = {
      {"MP3 over http", [](const Station& s) { return toLower(s.codec) == "mp3" && startsWith(s.playUrl(), "http://") && !s.hls; }},
      {"MP3 over https", [](const Station& s) { return toLower(s.codec) == "mp3" && startsWith(s.playUrl(), "https://") && !s.hls; }},
      {"AAC stream", [](const Station& s) { return (toLower(s.codec) == "aac" || toLower(s.codec) == "aac+") && !s.hls; }},
      {"Ogg stream", [](const Station& s) { return toLower(s.codec) == "ogg" && s.playable() && !s.hls; }},
      {"HLS stream", [](const Station& s) { return s.hls && s.playable(); }},
      {"Playlist address", [](const Station& s) {
         std::string u = toLower(s.url);
         return (u.find(".pls") != std::string::npos || u.find(".m3u") != std::string::npos) && !s.hls && s.playable();
       }},
  };
  for (auto& c : cases) {
    // try up to three candidates per case (stations come and go)
    int tries = 0;
    for (auto& s : top) {
      if (!c.f(s)) continue;
      if (tries++ >= 3) break;
      Report sub;
      sub.progress = progress;
      Station test = s;
      if (std::string(c.label) == "Playlist address") test.urlResolved.clear();  // make it resolve the playlist
      testStation(sub, c.label, test, 5.0);
      r.text += sub.text;
      if (sub.failures == 0) break;
      if (tries >= 3) ++r.failures;
    }
    if (tries == 0) r.note(std::string(c.label) + ": no station of this kind in the popular list today");
  }
  (void)pick;

  // 3. Radio sounds
  {
    const int rate = 48000;
    std::vector<float> buf(512 * 2);
    int bad = 0;
    double worstMs = 0;
    std::string worstId;
    uint32_t seed = 1;
    for (auto& p : radioProfiles()) {
      RadioDsp d(rate);
      DspSettings s;
      s.profileId = p.id;
      d.setSettings(s);
      auto t0 = std::chrono::steady_clock::now();
      bool finite = true;
      float peak = 0;
      for (int block = 0; block < rate / 512; ++block) {
        for (int i = 0; i < 512; ++i) {
          seed = seed * 1664525u + 1013904223u;
          float noise = ((seed >> 9) / 8388608.0f - 1.0f) * 0.1f;
          float tone = 0.3f * std::sin(2 * 3.14159265f * 220.0f * (block * 512 + i) / rate);
          buf[(size_t)i * 2] = tone + noise;
          buf[(size_t)i * 2 + 1] = tone - noise;
        }
        d.process(buf.data(), 512);
        for (float v : buf) {
          if (!std::isfinite(v)) finite = false;
          peak = std::max(peak, std::fabs(v));
        }
      }
      double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
      if (ms > worstMs) {
        worstMs = ms;
        worstId = p.id;
      }
      if (!finite || peak > 1.0001f) {
        ++bad;
        r.fail(format("Radio sound %s: %s, peak %.3f", p.id.c_str(), finite ? "finite" : "NOT FINITE", peak));
      }
    }
    if (bad == 0)
      r.ok(format("All %d radio sounds run cleanly; slowest %s took %.1f ms for 1 s of audio", (int)radioProfiles().size(),
                  worstId.c_str(), worstMs));
  }

  // 4. Recordings and stream addresses typed by hand
  testRecordings(r, pathJoin(platformAppDataDir(), "Self-test recordings"), false);
  testOggVorbis(r);
  testAddresses(r);
  testInternetList(r);
  testWeatherBackups(r);

  // 5. Audio device
  if (withAudioDevice) {
    auto out = platformCreateAudioOutput();
    std::atomic<int64_t> rendered{0};
    std::atomic<int> rateSeen{0};
    double phase = 0;
    AudioOutput* outp = out.get();
    if (out && out->start(
                   [&](float* o, int frames) {
                     int sr = outp->sampleRate() > 0 ? outp->sampleRate() : 48000;
                     rateSeen = sr;
                     for (int i = 0; i < frames; ++i) {
                       float v = 0.05f * (float)std::sin(phase);
                       phase += 2 * 3.14159265358979 * 440.0 / sr;
                       if (phase > 6.283185307) phase -= 6.283185307;
                       o[i * 2] = o[i * 2 + 1] = v;
                     }
                     rendered += frames;
                   },
                   err)) {
      sleepMs(1000);
      out->stop();
      int64_t frames = rendered.load();
      int sr = rateSeen.load();
      if (frames > sr / 2)
        r.ok(format("Sound device \"%s\" at %d Hz played a short quiet tone (%lld frames)", out->deviceName().c_str(),
                    out->sampleRate(), (long long)frames));
      else
        r.fail(format("Sound device \"%s\" opened but only rendered %lld frames in 1 s", out->deviceName().c_str(),
                      (long long)frames));
    } else {
      r.fail("Sound device couldn't be opened: " + err);
    }
  }

  r.line(r.failures == 0 ? "RESULT: everything passed." : format("RESULT: %d problem%s found.", r.failures, r.failures == 1 ? "" : "s"));
  okOut = r.failures == 0;
  return r.text;
}

}  // namespace wd
