// dsp_demo — renders test audio through every Berry Burst Radio profile and checks the sound engine.
//   build/dspdemo/dsp_demo [outdir]                  (default outdir: build/dspdemo)
//   build/dspdemo/dsp_demo --write-caltable <file>  measure every radio's loudness calibration at 44.1 and
//                                                   48 kHz and write the table (make dsp-caltable)
//   --all-wavs        also write a WAV for every researched model (by default only the hand-voiced radios)
//   --suggest-salts   after the checks, search new salts / vsalts that separate researched radios found
//                     alike, and print them
//   --fix-salts <file>  the same, and write them into that model table (core/dsp_model_table.h); then
//                     make dsp-caltable and run the demo again (make dsp-salts does all of it)
//   --dump <file>     write each radio's measured spectrum, noise and width (for tuning the voicer)
// Writes: <outdir>/profiles/<id>.wav (4 s each), tour.wav, tour_brands.wav, a few reception sweeps, and
// prints the catalog checks (ids, Type -> Brand -> Model menus), the calibration table's state, tables
// (loudness vs original, peak, CPU), click checks for live switches and for switching through every radio,
// reception sweeps, tuning levels, sample-rate and long-run stability checks, distinctness of every pair
// of radios (families' variants may be close), HD Radio acquisition times, the voicer's own checks and
// the self-test's time. Exit code 1 if a hard check fails. Mac only (uses `say` to render speech).
#include <pthread.h>
#include <sys/sysctl.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "dsp_blocks.h"
#include "dsp_models.h"
#include "dsp_profiles.h"
#include "radio_dsp.h"

using namespace wd;

namespace {

int gFailures = 0;
void fail(const std::string& what) {
  ++gFailures;
  std::printf("  FAIL: %s\n", what.c_str());
}

struct Audio {
  int rate = 48000;
  std::vector<float> s;  // interleaved stereo
  size_t frames() const { return s.size() / 2; }
};

// CPU seconds used by the calling thread (CPU figures stay right while other threads run).
double threadCpuSec() {
  timespec ts;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return double(ts.tv_sec) + 1e-9 * double(ts.tv_nsec);
}

// Runs fn(0..n-1) on every core. CPU figures measured inside are only rough (efficiency cores are slower):
// the heaviest radios are measured again afterwards on the main thread.
template <class F>
void parallelFor(size_t n, F fn) {
  const int cores = int(std::max(1u, std::thread::hardware_concurrency()));
  const size_t T = std::min<size_t>(size_t(std::min(cores, 16)), std::max<size_t>(1, n));
  std::atomic<size_t> next{0};
  std::vector<std::thread> pool;
  for (size_t t = 0; t < T; ++t)
    pool.emplace_back([&] {
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
      for (size_t i = next++; i < n; i = next++) fn(i);
    });
  for (auto& th : pool) th.join();
}

// ---------------- WAV I/O ----------------

bool readWav(const std::string& path, Audio& out) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  std::vector<unsigned char> d;
  unsigned char buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
  std::fclose(f);
  if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4)) return false;
  auto u16 = [&](size_t o) { return unsigned(d[o]) | (unsigned(d[o + 1]) << 8); };
  auto u32 = [&](size_t o) { return u16(o) | (u16(o + 2) << 16); };
  int channels = 0, bits = 0, fmt = 0;
  size_t pos = 12;
  while (pos + 8 <= d.size()) {
    const size_t len = u32(pos + 4);
    if (!std::memcmp(d.data() + pos, "fmt ", 4)) {
      fmt = int(u16(pos + 8));
      channels = int(u16(pos + 10));
      out.rate = int(u32(pos + 12));
      bits = int(u16(pos + 22));
    } else if (!std::memcmp(d.data() + pos, "data", 4)) {
      if (fmt != 1 || bits != 16 || channels < 1) return false;
      const size_t count = std::min(len, d.size() - pos - 8) / (2 * size_t(channels));
      out.s.resize(count * 2);
      for (size_t i = 0; i < count; ++i) {
        float v[2];
        for (int c = 0; c < 2; ++c) {
          const int ch = std::min(c, channels - 1);
          const int16_t x = int16_t(u16(pos + 8 + (i * size_t(channels) + size_t(ch)) * 2));
          v[c] = float(x) / 32768.0f;
        }
        out.s[2 * i] = v[0];
        out.s[2 * i + 1] = v[1];
      }
      return true;
    }
    pos += 8 + len + (len & 1);
  }
  return false;
}

bool writeWav(const std::string& path, const float* s, size_t frames, int rate) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  auto w32 = [&](uint32_t v) {
    unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24)};
    std::fwrite(b, 1, 4, f);
  };
  auto w16 = [&](uint16_t v) {
    unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)};
    std::fwrite(b, 1, 2, f);
  };
  const uint32_t dataBytes = uint32_t(frames * 4);
  std::fwrite("RIFF", 1, 4, f);
  w32(36 + dataBytes);
  std::fwrite("WAVEfmt ", 1, 8, f);
  w32(16);
  w16(1);
  w16(2);
  w32(uint32_t(rate));
  w32(uint32_t(rate) * 4);
  w16(4);
  w16(16);
  std::fwrite("data", 1, 4, f);
  w32(dataBytes);
  std::vector<int16_t> pcm(frames * 2);
  for (size_t i = 0; i < frames * 2; ++i) {
    const float v = std::max(-1.0f, std::min(1.0f, s[i]));
    pcm[i] = int16_t(std::lrint(v * 32767.0f));
  }
  std::fwrite(pcm.data(), 2, pcm.size(), f);
  std::fclose(f);
  return true;
}

// ---------------- test material ----------------

float midiHz(int note) { return 440.0f * std::pow(2.0f, float(note - 69) / 12.0f); }

Audio makeMusic(int rate, float seconds) {
  Audio a;
  a.rate = rate;
  const size_t n = size_t(seconds * float(rate));
  a.s.assign(n * 2, 0.0f);
  dsp::Rng rng(99);
  const float beat = 0.6f;  // 100 BPM
  const int chords[4][4] = {{48, 55, 64, 67}, {45, 52, 60, 64}, {41, 53, 60, 65}, {43, 55, 62, 67}};
  const int roots[4] = {36, 33, 29, 31};
  float hpPrev = 0, hatEnv = 0, crashEnv = 0, snareEnv = 0, kickEnv = 0, kickPh = 0, bassLp = 0;
  for (size_t i = 0; i < n; ++i) {
    const float t = float(i) / float(rate);
    const int bar = int(t / (4 * beat)) % 4;
    const float inBar = std::fmod(t, 4 * beat);
    const float inBeat = std::fmod(t, beat);
    const int beatIdx = int(inBar / beat);
    float L = 0, R = 0;
    // pad: saw-ish chords with gentle attack
    const float padEnv = std::min(1.0f, inBar / 0.08f) * (0.75f + 0.25f * std::cos(inBar * 2.0f));
    for (int k = 0; k < 4; ++k) {
      const float f = midiHz(chords[bar][k]);
      float v = 0;
      for (int h = 1; h <= 8; ++h) {
        if (f * float(h) > float(rate) * 0.45f) break;
        v += std::sin(dsp::kTwoPiF * f * float(h) * t * (1.0f + 0.0007f * float(k))) / float(h);
      }
      const float pan = 0.25f + 0.5f * float(k) / 3.0f;
      L += v * 0.045f * padEnv * (1.0f - pan);
      R += v * 0.045f * padEnv * pan;
    }
    // bass: eighth notes, square-ish, low-passed
    {
      const float f = midiHz(roots[bar]);
      const float e8 = std::fmod(t, beat * 0.5f);
      const float env = std::exp(-e8 * 6.0f);
      const float sq = std::sin(dsp::kTwoPiF * f * t) + 0.33f * std::sin(3 * dsp::kTwoPiF * f * t) +
                       0.2f * std::sin(5 * dsp::kTwoPiF * f * t);
      bassLp += 0.08f * (sq * env - bassLp);
      L += bassLp * 0.35f;
      R += bassLp * 0.35f;
    }
    // kick on 1 and 3
    if ((beatIdx == 0 || beatIdx == 2) && inBeat < 1.0f / float(rate) * 1.5f) {
      kickEnv = 1.0f;
      kickPh = 0;
    }
    if (kickEnv > 1e-4f) {
      const float kt = inBeat;
      const float f = 45.0f + 80.0f * std::exp(-kt * 30.0f);
      kickPh += dsp::kTwoPiF * f / float(rate);
      const float k = std::sin(kickPh) * kickEnv * 0.6f;
      L += k;
      R += k;
      kickEnv *= std::exp(-1.0f / (0.12f * float(rate)));
    }
    // snare on 2 and 4
    if ((beatIdx == 1 || beatIdx == 3) && inBeat < 1.5f / float(rate)) snareEnv = 1.0f;
    if (snareEnv > 1e-4f) {
      const float sn = (rng.bi() * 0.7f + 0.3f * std::sin(dsp::kTwoPiF * 185.0f * t)) * snareEnv * 0.3f;
      L += sn * 0.9f;
      R += sn;
      snareEnv *= std::exp(-1.0f / (0.09f * float(rate)));
    }
    // hi-hat eighths (bright, right)
    if (std::fmod(t, beat * 0.5f) < 1.5f / float(rate)) hatEnv = 1.0f;
    const float wn = rng.bi();
    const float hp = wn - hpPrev;
    hpPrev = wn;
    if (hatEnv > 1e-4f) {
      L += hp * hatEnv * 0.05f;
      R += hp * hatEnv * 0.09f;
      hatEnv *= std::exp(-1.0f / (0.03f * float(rate)));
    }
    // crash cymbal at each bar start (bright, wide)
    if (inBar < 1.5f / float(rate)) crashEnv = 1.0f;
    if (crashEnv > 1e-4f) {
      L += hp * crashEnv * 0.06f;
      R += rng.bi() * crashEnv * 0.045f;
      crashEnv *= std::exp(-1.0f / (1.1f * float(rate)));
    }
    a.s[2 * i] = L;
    a.s[2 * i + 1] = R;
  }
  // normalize to about -16 dBFS RMS, gentle clip
  double sq = 0;
  for (float v : a.s) sq += double(v) * v;
  const float g = float(0.16 / std::sqrt(sq / double(a.s.size())));
  for (float& v : a.s) v = dsp::fastTanh(v * g * 1.1f) / 1.1f;
  return a;
}

Audio makeSpeech(const std::string& dir) {
  Audio a;
  const std::string aiff = dir + "/speech.aiff", wav = dir + "/speech.wav";
  const std::string cmd1 =
      "say -v Alex -o '" + aiff +
      "' 'Good evening, and welcome to Berry Burst Radio. Clear skies tonight, with a low of forty two degrees. "
      "And now, back to the music.' >/dev/null 2>&1";
  const std::string cmd2 = "afconvert -f WAVE -d LEI16@48000 '" + aiff + "' '" + wav + "' >/dev/null 2>&1";
  if (std::system(cmd1.c_str()) != 0 || std::system(cmd2.c_str()) != 0 || !readWav(wav, a) || a.rate != 48000) {
    std::printf("  (speech rendering unavailable; using music only)\n");
    a.s.clear();
    return a;
  }
  double sq = 0;
  for (float v : a.s) sq += double(v) * v;
  const float g = float(0.2 / std::sqrt(std::max(1e-12, sq / double(std::max<size_t>(1, a.s.size())))));
  for (float& v : a.s) v = std::max(-1.0f, std::min(1.0f, v * g));
  return a;
}

// Speech over a music bed, then music alone: like a DJ talking over an intro.
Audio makeRadioMix(const Audio& music, const Audio& speech, float seconds) {
  Audio a;
  a.rate = music.rate;
  const size_t n = size_t(seconds * float(a.rate));
  a.s.assign(n * 2, 0.0f);
  const size_t sp = speech.frames();
  for (size_t i = 0; i < n; ++i) {
    const size_t mi = i % music.frames();
    const bool talking = i < sp;
    const float bed = talking ? 0.35f : 1.0f;
    float l = music.s[2 * mi] * bed, r = music.s[2 * mi + 1] * bed;
    if (talking) {
      l += speech.s[2 * i];
      r += speech.s[2 * i + 1];
    }
    a.s[2 * i] = std::max(-1.0f, std::min(1.0f, l));
    a.s[2 * i + 1] = std::max(-1.0f, std::min(1.0f, r));
  }
  return a;
}

// ---------------- measurement ----------------

struct Stats {
  double loudness = 0;  // K-weighted mean square (dB)
  float peak = 0;
  size_t bad = 0;  // NaN / Inf
};

Stats measure(const float* s, size_t frames, int rate, size_t skip) {
  Stats st;
  dsp::KWeighting k[2];
  k[0].init(rate);
  k[1].init(rate);
  double sum = 0;
  size_t cnt = 0;
  for (size_t i = 0; i < frames; ++i) {
    for (int c = 0; c < 2; ++c) {
      const float v = s[2 * i + size_t(c)];
      if (!std::isfinite(v)) {
        ++st.bad;
        continue;
      }
      st.peak = std::max(st.peak, std::fabs(v));
      const float kv = k[c].process(v);
      if (i >= skip) sum += double(kv) * kv;
    }
    if (i >= skip) ++cnt;
  }
  st.loudness = 10.0 * std::log10(std::max(1e-20, sum / double(std::max<size_t>(1, cnt))));
  return st;
}

double rmsDb(const float* s, size_t frames) {
  double sq = 0;
  for (size_t i = 0; i < frames * 2; ++i) sq += double(s[i]) * s[i];
  return 10.0 * std::log10(std::max(1e-20, sq / double(std::max<size_t>(1, frames * 2))));
}

// Runs `in` through a fresh engine with `id` (after a short pre-roll so the switch from the original
// has finished), in blocks of `block` frames. Returns processed audio and CPU seconds.
std::vector<float> render(const Audio& in, const std::string& id, const Adjustments& adj, int block, double* cpuSec,
                          bool bypass = false) {
  RadioDsp dsp(in.rate);
  DspSettings s;
  s.profileId = id;
  s.adj = adj;
  s.bypass = bypass;
  dsp.setSettings(s);
  std::vector<float> pre(size_t(in.rate / 10) * 2, 0.0f);
  dsp.process(pre.data(), int(pre.size() / 2));
  std::vector<float> out = in.s;
  const double t0 = threadCpuSec();
  for (size_t off = 0; off < in.frames(); off += size_t(block)) {
    const int n = int(std::min(size_t(block), in.frames() - off));
    dsp.process(out.data() + off * 2, n);
  }
  if (cpuSec) *cpuSec = threadCpuSec() - t0;
  return out;
}

float maxJump(const float* s, size_t from, size_t to) {
  float m = 0;
  for (size_t i = std::max<size_t>(from, 1); i < to; ++i)
    for (int c = 0; c < 2; ++c) m = std::max(m, std::fabs(s[2 * i + size_t(c)] - s[2 * (i - 1) + size_t(c)]));
  return m;
}

// Long-term spectrum of the mono sum in 1/3-octave bands (63 Hz .. 10 kHz), in dB around its mean.
std::vector<double> bandSpectrum(const float* s, size_t frames, int rate) {
  const int N = 4096;
  dsp::Fft fft;
  fft.init(N);
  std::vector<float> re(N), im(N), win(N);
  for (int i = 0; i < N; ++i) win[size_t(i)] = 0.5f - 0.5f * std::cos(dsp::kTwoPiF * float(i) / float(N));
  std::vector<double> pw(N / 2 + 1, 0.0);
  for (size_t off = 0; off + size_t(N) <= frames; off += size_t(N)) {
    for (int i = 0; i < N; ++i) {
      re[size_t(i)] = 0.5f * (s[2 * (off + size_t(i))] + s[2 * (off + size_t(i)) + 1]) * win[size_t(i)];
      im[size_t(i)] = 0.0f;
    }
    fft.transform(re.data(), im.data(), false);
    for (int k = 0; k <= N / 2; ++k) pw[size_t(k)] += double(re[size_t(k)]) * re[size_t(k)] + double(im[size_t(k)]) * im[size_t(k)];
  }
  std::vector<double> bands;
  double mean = 0;
  for (int b = 0; b < 23; ++b) {
    const double fc = 63.0 * std::pow(2.0, b / 3.0);
    const int k0 = std::max(1, int(fc * std::pow(2.0, -1.0 / 6.0) * N / rate + 0.5));
    const int k1 = std::max(k0, std::min(N / 2, int(fc * std::pow(2.0, 1.0 / 6.0) * N / rate + 0.5)));
    double e = 1e-20;
    for (int k = k0; k <= k1; ++k) e += pw[size_t(k)];
    bands.push_back(10.0 * std::log10(e / double(k1 - k0 + 1)));
    mean += bands.back();
  }
  mean /= double(bands.size());
  for (double& v : bands) v -= mean;
  return bands;
}

// Side-to-mid energy ratio (dB): how wide the stereo image is. Mono gives about -100.
double widthDb(const float* s, size_t frames) {
  double m = 1e-20, d = 1e-20;
  for (size_t i = 0; i < frames; ++i) {
    const double a = 0.5 * (s[2 * i] + s[2 * i + 1]), b = 0.5 * (s[2 * i] - s[2 * i + 1]);
    m += a * a;
    d += b * b;
  }
  return 10.0 * std::log10(d / m);
}

// Level of the difference between two renders, relative to the reference (dB).
double diffDb(const std::vector<float>& a, const std::vector<float>& ref, size_t from) {
  double d = 1e-20, r = 1e-20;
  for (size_t i = from * 2; i < ref.size(); ++i) {
    const double x = double(a[i]) - ref[i];
    d += x * x;
    r += double(ref[i]) * ref[i];
  }
  return 10.0 * std::log10(d / r);
}

Audio slice(const Audio& a, double seconds) {
  Audio o;
  o.rate = a.rate;
  const size_t n = std::min(a.frames(), size_t(seconds * a.rate));
  o.s.assign(a.s.begin(), a.s.begin() + long(n * 2));
  return o;
}

// A radio's fixed-filter response in the same 1/3-octave bands as bandSpectrum (mean removed): predicts
// how a change to its settings moves its measured spectrum.
std::vector<double> analyticBands(const dsp::ProfileParams& p) {
  static const std::vector<double> hz = [] {
    std::vector<double> v;
    for (int b = 0; b < 23; ++b)
      for (int k = -2; k <= 2; ++k) v.push_back(63.0 * std::pow(2.0, (b + k / 6.0) / 3.0));
    return v;
  }();
  const std::vector<double> r = dsp::paramsResponseDb(p, 48000, hz);
  std::vector<double> o(23, 0.0);
  double mean = 0;
  for (int b = 0; b < 23; ++b) {
    double e = 0;
    for (int k = 0; k < 5; ++k) e += std::pow(10.0, r[size_t(b * 5 + k)] / 10.0);
    o[size_t(b)] = 10.0 * std::log10(e / 5.0);
    mean += o[size_t(b)] / 23.0;
  }
  for (double& v : o) v -= mean;
  return o;
}

double toneDistance(const std::vector<double>& x, const std::vector<double>& y) {
  double s2 = 0;
  for (size_t k = 0; k < x.size() && k < y.size(); ++k) s2 += (x[k] - y[k]) * (x[k] - y[k]);
  return std::sqrt(s2 / double(std::max<size_t>(1, x.size())));
}

// A float as a C++ literal that reads back exactly.
std::string floatLiteral(float v) {
  char b[48];
  std::snprintf(b, sizeof b, "%.9g", double(v));
  std::string t = b;
  if (t.find_first_of(".eEn") == std::string::npos) t += ".0";
  return t + "f";
}

// Measures every radio's loudness calibration at the table's rates and writes core/dsp_caltable.h.
int writeCalTable(const std::string& path) {
  const auto& defs = dsp::profileDefs();
  const auto variants = dsp::calibrationVariants();
  struct Row {
    std::string id;
    int rate, sub;
    uint32_t fp;
    dsp::CalValue v;
  };
  std::vector<Row> rows;
  const auto t0 = std::chrono::steady_clock::now();
  for (int rate : dsp::kCalTableRates) {
    std::vector<dsp::CalValue> vals(variants.size());
    parallelFor(variants.size(), [&](size_t i) {
      vals[i] = dsp::measureRadioCalibration(variants[i].first, rate, variants[i].second);
    });
    for (size_t i = 0; i < variants.size(); ++i) {
      const dsp::ProfileDef& d = defs[size_t(variants[i].first)];
      if (d.info.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos) {
        std::printf("bad id %s\n", d.info.id.c_str());
        return 1;
      }
      rows.push_back({d.info.id, rate, variants[i].second ? 1 : 0, dsp::profileFingerprint(d), vals[i]});
    }
  }
  std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
    if (a.id != b.id) return a.id < b.id;
    if (a.rate != b.rate) return a.rate < b.rate;
    return a.sub < b.sub;
  });
  const std::string tmp = path + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "w");
  if (!f) {
    std::printf("cannot write %s\n", tmp.c_str());
    return 1;
  }
  std::fprintf(f,
               "// Generated by tools/dsp_demo --write-caltable (make dsp-caltable): do not edit by hand.\n"
               "// The loudness calibration of every radio at 44.1 and 48 kHz, so that no radio has to be measured\n"
               "// when the app runs. An entry is used only while its fingerprint matches the radio as it is now.\n"
               "// %zu radios, %zu entries.\n"
               "#pragma once\n"
               "#include \"dsp_profiles.h\"\n\n"
               "namespace wd {\n"
               "namespace dsp {\n\n"
               "static const CalTableEntry kCalTable[] = {\n",
               defs.size(), rows.size());
  for (const Row& r : rows)
    std::fprintf(f, "    {\"%s\", %d, %d, 0x%08Xu, %s, %s, %s},\n", r.id.c_str(), r.rate, r.sub, unsigned(r.fp),
                 floatLiteral(r.v.makeup).c_str(), floatLiteral(r.v.sRef).c_str(), floatLiteral(r.v.alpha).c_str());
  std::fprintf(f,
               "    {nullptr, 0, 0, 0u, 0.0f, 0.0f, 0.0f},\n"
               "};\n\n"
               "}  // namespace dsp\n"
               "}  // namespace wd\n");
  if (std::fclose(f) != 0 || std::rename(tmp.c_str(), path.c_str()) != 0) {
    std::printf("cannot write %s\n", path.c_str());
    return 1;
  }
  std::printf("Wrote %s: %zu entries for %zu radios at 44.1 and 48 kHz (%.1f s)\n", path.c_str(), rows.size(),
              defs.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  return 0;
}

}  // namespace

// ---------------- new salts for researched radios found alike ----------------
// A researched model's sound comes from its facts, its family's signature (drawn from brand + family + salt)
// and its own small differences (drawn from its id + vsalt). When radios of different families come out
// alike, the newer family (later in the model table) gets another salt; when two models of one family are
// the same, the newer model gets another vsalt. A candidate's spectrum is predicted from its fixed filters
// (measured spectrum - response of the measured settings + response of the candidate's); its noise and
// width from its static and stereo width. The prediction ranks the candidates (with margins: a new salt
// should clear 2.2 dB in tone) but leaves out the nonlinear parts (of 96 new salts predicted clear, 8 came
// out alike), so each candidate is then measured before it is taken: put in the catalog in place of the
// radio (replaceProfileForTest) and rendered as section 1 renders it. The next run measures the same.
double audibleFloor(double dbfs) { return std::max(dbfs, -85.0); }  // quieter backgrounds are not heard

// One radio's sound in section 1's terms: 1/3-octave spectrum, background (dBFS), width, loudness change.
struct Measured {
  std::vector<double> spectrum;
  double floor = 0, width = 0, delta = 0;
};
constexpr int kMeasureTries = 24;  // candidates measured per family or model before the best is taken

struct SaltSearch {
  std::map<std::string, std::pair<int, int>> changes;  // radio id -> (salt, vsalt)
  std::vector<std::string> log;                       // one line per family or model changed
  std::vector<std::string> unresolved;                // alike pairs of hand-voiced radios
  size_t before = 0, beforeFam = 0, after = 0, afterFam = 0;
  int passes = 0, measured = 0;  // measured: candidates rendered
};

SaltSearch searchSalts(const std::vector<RadioProfileInfo>& profiles, const std::vector<dsp::ProfileDef>& defs,
                       const std::vector<std::vector<double>>& spectra, const std::vector<double>& floors,
                       const std::vector<double>& widths, const std::function<Measured(size_t)>& measureNow) {
  using dsp::ModelRow;
  SaltSearch res;
  size_t nRows = 0;
  const ModelRow* rows = dsp::modelRows(nRows);
  std::unordered_map<std::string, size_t> rowOf;
  for (size_t r = 0; r < nRows; ++r) rowOf[rows[r].id] = r;
  const size_t N = profiles.size();
  struct St {
    std::vector<double> s;  // 1/3-octave spectrum, mean removed
    double f = 0, w = 0;    // background (dBFS, as heard) and width (side/mid dB)
  };
  std::vector<St> cur(N);
  std::vector<std::vector<double>> aMeas(N);
  std::vector<ModelRow> row(N);
  std::vector<int> rowIx(N, -1), famId(N, -1);
  std::map<std::string, int> famIds;
  std::vector<std::vector<size_t>> members;  // famId -> its researched radios
  for (size_t i = 0; i < N; ++i) {
    cur[i] = {spectra[i], audibleFloor(floors[i]), std::max(widths[i], -40.0)};
    const std::string key = defs[i].family.empty() ? "#" + profiles[i].id : defs[i].family;
    auto it = famIds.find(key);
    if (it == famIds.end()) {
      it = famIds.emplace(key, int(members.size())).first;
      members.emplace_back();
    }
    famId[i] = it->second;
    if (!defs[i].researched) continue;
    members[size_t(famId[i])].push_back(i);
    rowIx[i] = int(rowOf.at(profiles[i].id));
    row[i] = rows[rowIx[i]];
    aMeas[i] = analyticBands(defs[i].p);
  }
  std::vector<std::string> famName(members.size());
  for (const auto& f : famIds) famName[size_t(f.second)] = f.first;
  std::map<int, std::vector<size_t>> byRoom;  // only radios in the same room can be alike
  for (size_t i = 0; i < N; ++i)
    if (!defs[i].p.passthrough) byRoom[int(profiles[i].defaultRoom)].push_back(i);

  auto predict = [&](size_t i, const ModelRow& r) {
    const dsp::ProfileDef d = dsp::voiceModel(r);
    const std::vector<double> a = analyticBands(d.p);
    St st;
    st.s.resize(spectra[i].size());
    double mean = 0;
    for (size_t k = 0; k < st.s.size(); ++k) {
      st.s[k] = spectra[i][k] - aMeas[i][k] + a[k];
      mean += st.s[k] / double(st.s.size());
    }
    for (double& v : st.s) v -= mean;
    const dsp::ProfileParams& p0 = defs[i].p;
    st.f = audibleFloor(floors[i] + ((p0.staticAmt > 0 && d.p.staticAmt > 0)
                                         ? 20.0 * std::log10(double(d.p.staticAmt) / p0.staticAmt) : 0.0));
    st.w = std::max(widths[i], -40.0) + ((p0.stereoWidth > 0 && d.p.stereoWidth > 0)
                                             ? 20.0 * std::log10(double(d.p.stereoWidth) / p0.stereoWidth) : 0.0);
    return st;
  };
  // The demo's checks, with margins m (0 = the check itself).
  auto alike = [](const St& x, const St& y, double m) {
    if (std::fabs(x.f - y.f) >= 6.0 + 3.0 * m || std::fabs(x.w - y.w) >= 4.0 + m) return false;
    return toneDistance(x.s, y.s) < 1.5 + 0.35 * m;
  };
  auto tooClose = [](const St& x, const St& y, double m) {
    if (std::fabs(x.f - y.f) >= 1.5 + 1.5 * m || std::fabs(x.w - y.w) >= 1.0 + 0.5 * m) return false;
    return toneDistance(x.s, y.s) < 0.25 + 0.15 * m;
  };
  // How much a candidate state x of radio i would clash with radio j: 0 when clear with margins.
  auto cost = [&](const St& x, const St& y, bool sameFamily) {
    if (sameFamily) {
      if (!tooClose(x, y, 1)) return 0.0;
      const double d = toneDistance(x.s, y.s);
      return (tooClose(x, y, 0) ? 10.0 : 0.0) + (0.4 - d) * (0.4 - d);
    }
    if (!alike(x, y, 2)) return 0.0;
    const double d = toneDistance(x.s, y.s);
    return (alike(x, y, 0) ? 10.0 : 0.0) + (2.2 - d) * (2.2 - d);
  };
  auto collect = [&](std::vector<std::pair<size_t, size_t>>& cross, std::vector<std::pair<size_t, size_t>>& fam) {
    cross.clear();
    fam.clear();
    for (const auto& rm : byRoom)
      for (size_t x = 0; x < rm.second.size(); ++x)
        for (size_t y = x + 1; y < rm.second.size(); ++y) {
          const size_t a = rm.second[x], b = rm.second[y];
          const bool same = famId[a] == famId[b];
          if (same ? tooClose(cur[a], cur[b], 0) : alike(cur[a], cur[b], 0)) (same ? fam : cross).emplace_back(a, b);
        }
  };
  auto firstRow = [&](int f) {
    int r = INT_MAX;
    for (size_t i : members[size_t(f)]) r = std::min(r, rowIx[i]);
    return r;
  };
  // Measures the radios `who` with salt (family) or vsalt (one model) s: each is put in the catalog in place
  // of its voicing, measured as section 1 measures it, and put back.
  auto measureWith = [&](const std::vector<size_t>& who, bool family, int s, std::vector<St>& st,
                         std::vector<double>& loud) {
    std::vector<dsp::ProfileDef> saved;
    for (size_t i : who) {
      ModelRow r = row[i];
      (family ? r.salt : r.vsalt) = (unsigned char)s;
      saved.push_back(defs[i]);  // a copy: defs is the catalog itself
      dsp::replaceProfileForTest(dsp::profileIndex(profiles[i].id), dsp::voiceModel(r));
    }
    st.assign(who.size(), St());
    loud.assign(who.size(), 0.0);
    parallelFor(who.size(), [&](size_t k) {
      const Measured m = measureNow(who[k]);
      st[k] = {m.spectrum, audibleFloor(m.floor), std::max(m.width, -40.0)};
      loud[k] = m.delta;
    });
    for (size_t k = 0; k < who.size(); ++k)
      dsp::replaceProfileForTest(dsp::profileIndex(profiles[who[k]].id), saved[k]);
  };
  // How many of the demo's checks the radios `who` in states st fail: alike a radio of another family, too
  // close to a model of their own, or more than 1.9 dB from the original's loudness (the demo allows 2).
  auto clashes = [&](const std::vector<size_t>& who, const std::vector<St>& st, const std::vector<double>& loud) {
    const int f = famId[who[0]];
    int n = 0;
    for (size_t k = 0; k < who.size(); ++k) {
      const size_t i = who[k];
      if (std::fabs(loud[k]) > 1.9) ++n;
      for (size_t j : byRoom.at(int(profiles[i].defaultRoom))) {
        if (std::find(who.begin(), who.end(), j) != who.end()) continue;
        if (famId[j] == f ? tooClose(st[k], cur[j], 0) : alike(st[k], cur[j], 0)) ++n;
      }
      for (size_t k2 = k + 1; k2 < who.size(); ++k2) n += tooClose(st[k], st[k2], 0) ? 1 : 0;
    }
    return n;
  };
  // Ranks every salt (family) or vsalt (one model) by its predicted clashes, then measures the best ones
  // and takes the first that passes, else the one that fails fewest checks (if fewer than now).
  auto reroll = [&](const std::vector<size_t>& who, bool family) {
    const int fam = famId[who[0]];
    std::vector<double> costOf(256, 0.0), clearOf(256, 1e9);
    std::vector<std::vector<St>> stOf(256);
    parallelFor(256, [&](size_t s) {
      std::vector<St>& st = stOf[s];
      for (size_t i : who) {
        ModelRow r = row[i];
        (family ? r.salt : r.vsalt) = (unsigned char)s;
        st.push_back(predict(i, r));
      }
      double c = 0, clear = 1e9;
      for (size_t k = 0; k < who.size(); ++k) {
        const size_t i = who[k];
        for (size_t j : byRoom.at(int(profiles[i].defaultRoom))) {
          if (std::find(who.begin(), who.end(), j) != who.end()) continue;
          const bool same = famId[j] == fam;
          c += cost(st[k], cur[j], same);
          if (!same) clear = std::min(clear, toneDistance(st[k].s, cur[j].s));
        }
        for (size_t k2 = k + 1; k2 < who.size(); ++k2) c += cost(st[k], st[k2], true);
      }
      costOf[s] = c;
      clearOf[s] = clear;
    });
    const int old = family ? row[who[0]].salt : row[who[0]].vsalt;
    std::vector<int> order;
    for (int s = 0; s < 256; ++s)
      if (s != old) order.push_back(s);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
      if (std::fabs(costOf[size_t(a)] - costOf[size_t(b)]) > 1e-9) return costOf[size_t(a)] < costOf[size_t(b)];
      return clearOf[size_t(a)] > clearOf[size_t(b)];
    });
    std::vector<St> bestSt;
    for (size_t i : who) bestSt.push_back(cur[i]);
    int best = old, bestN = clashes(who, bestSt, std::vector<double>(who.size(), 0.0)), tries = 0;
    for (int s : order) {
      if (bestN == 0 || tries >= kMeasureTries) break;
      ++tries;
      std::vector<St> st;
      std::vector<double> loud;
      measureWith(who, family, s, st, loud);
      const int n = clashes(who, st, loud);
      if (n < bestN) {
        best = s;
        bestN = n;
        bestSt = st;
      }
    }
    res.measured += tries;
    if (best == old) return;
    double clear = 1e9;  // measured: the nearest radio of another family in the same room, in tone
    for (size_t k = 0; k < who.size(); ++k) {
      const size_t i = who[k];
      cur[i] = bestSt[k];
      (family ? row[i].salt : row[i].vsalt) = (unsigned char)best;
      res.changes[profiles[i].id] = {row[i].salt, row[i].vsalt};
      for (size_t j : byRoom.at(int(profiles[i].defaultRoom)))
        if (famId[j] != fam) clear = std::min(clear, toneDistance(cur[i].s, cur[j].s));
    }
    char line[256];
    std::snprintf(line, sizeof line, "%s %-40s %3d -> %3d  (%zu model%s, %d measured, nearest other family %.2f dB%s)",
                  family ? "salt " : "vsalt", family ? famName[size_t(fam)].c_str() : profiles[who[0]].id.c_str(), old,
                  best, who.size(), who.size() == 1 ? "" : "s", tries, clear, bestN ? ", still alike" : "");
    res.log.push_back(line);
  };

  std::vector<std::pair<size_t, size_t>> cross, fam;
  collect(cross, fam);
  res.before = cross.size();
  res.beforeFam = fam.size();
  std::set<std::string> handPairs;
  for (int pass = 0; pass < 4 && (!cross.empty() || !fam.empty()); ++pass) {
    ++res.passes;
    std::set<std::pair<int, int>> famTargets;      // (-first row, family): newest first
    std::set<std::pair<int, size_t>> varTargets;   // (-row, radio)
    for (const auto& c : cross) {
      const bool ra = defs[c.first].researched, rb = defs[c.second].researched;
      if (!ra && !rb) {
        handPairs.insert(profiles[c.first].id + " ~ " + profiles[c.second].id);
        continue;
      }
      const int fa = famId[c.first], fb = famId[c.second];
      const int pick = !ra ? fb : !rb ? fa : (firstRow(fa) > firstRow(fb) ? fa : fb);
      famTargets.insert({-firstRow(pick), pick});
    }
    for (const auto& c : fam) {
      const size_t pick = rowIx[c.first] > rowIx[c.second] ? c.first : c.second;
      if (defs[pick].researched) varTargets.insert({-rowIx[pick], pick});
    }
    for (const auto& t : famTargets) {
      const std::vector<size_t>& who = members[size_t(t.second)];
      bool clash = false;  // an earlier change may have settled it
      for (size_t i : who)
        for (size_t j : byRoom.at(int(profiles[i].defaultRoom)))
          if (!clash && famId[j] != t.second && alike(cur[i], cur[j], 0)) clash = true;
      if (clash) reroll(who, true);
    }
    for (const auto& t : varTargets) {
      bool clash = false;
      for (size_t j : members[size_t(famId[t.second])])
        if (!clash && j != t.second && tooClose(cur[t.second], cur[j], 0)) clash = true;
      if (clash) reroll({t.second}, false);
    }
    collect(cross, fam);
  }
  res.after = cross.size();
  res.afterFam = fam.size();
  res.unresolved.assign(handPairs.begin(), handPairs.end());
  return res;
}

// Writes changed salts into the model table: only the salt and vsalt of the rows named change.
bool writeSalts(const std::string& path, const std::map<std::string, std::pair<int, int>>& changes, size_t& written) {
  written = 0;
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  std::string text;
  char buf[65536];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
  std::fclose(f);
  std::string out;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    std::string line = text.substr(pos, eol - pos);
    const size_t p = line.find_first_not_of(" \t");
    if (p != std::string::npos && line.compare(p, 2, "{\"") == 0) {
      const size_t q = line.find('"', p + 2);
      const auto it = q == std::string::npos ? changes.end() : changes.find(line.substr(p + 2, q - p - 2));
      if (it != changes.end()) {
        std::vector<std::pair<size_t, size_t>> fields;  // [start, end) of each initializer
        bool inStr = false;
        size_t start = p + 1;
        for (size_t k = p + 1; k < line.size(); ++k) {
          const char ch = line[k];
          if (inStr) {
            if (ch == '\\') ++k;
            else if (ch == '"') inStr = false;
            continue;
          }
          if (ch == '"') inStr = true;
          else if (ch == ',' || ch == '}') {
            fields.push_back({start, k});
            start = k + 1;
            if (ch == '}') break;
          }
        }
        // id, type, brand, model, family, era, bands, stereo, speakerIn, speakers, tweeters, cabinet, power,
        // circuit, watts, amKHz, agc, features, salt (18), vsalt (19), voice, name, desc
        constexpr size_t kFields = 23, kSalt = 18, kVsalt = 19;
        if (fields.size() != kFields) {
          std::printf("  %s: row %s does not have %zu fields\n", path.c_str(), it->first.c_str(), kFields);
          return false;
        }
        auto put = [&](size_t fi, int v) {
          const size_t a = line.find_first_not_of(" \t", fields[fi].first);
          size_t b = fields[fi].second;
          if (a >= b) return false;
          while (b > a && (line[b - 1] == ' ' || line[b - 1] == '\t')) --b;
          line.replace(a, b - a, std::to_string(v));
          return true;
        };
        // vsalt first: replacing it leaves the salt's position as it was
        if (!put(kVsalt, it->second.second) || !put(kSalt, it->second.first)) {
          std::printf("  %s: row %s has an empty salt or vsalt\n", path.c_str(), it->first.c_str());
          return false;
        }
        ++written;
      }
    }
    out += line;
    if (eol < text.size()) out += '\n';
    pos = eol + 1;
  }
  if (written != changes.size()) {  // a row not on one line, or not in this file
    std::printf("  %s: found %zu of the %zu rows to change; nothing written\n", path.c_str(), written,
                changes.size());
    return false;
  }
  const std::string tmp = path + ".tmp";
  FILE* o = std::fopen(tmp.c_str(), "wb");
  if (!o) return false;
  const bool ok = std::fwrite(out.data(), 1, out.size(), o) == out.size();
  if (std::fclose(o) != 0 || !ok) return false;
  return std::rename(tmp.c_str(), path.c_str()) == 0;
}

int main(int argc, char** argv) {
  std::string dir = "build/dspdemo";
  bool allWavs = false, suggestSalts = false;
  std::string dumpPath, fixSaltsPath;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--write-caltable" && i + 1 < argc) return writeCalTable(argv[i + 1]);
    if (a == "--all-wavs") allWavs = true;
    else if (a == "--suggest-salts") suggestSalts = true;
    else if (a == "--fix-salts" && i + 1 < argc) fixSaltsPath = argv[++i];
    else if (a == "--dump" && i + 1 < argc) dumpPath = argv[++i];
    else dir = a;
  }
  std::system(("mkdir -p '" + dir + "/profiles'").c_str());
  const auto& profiles = radioProfiles();
  const auto& defs = dsp::profileDefs();
  std::printf("Berry Burst Radio sound engine: %zu radios in %zu categories\n", profiles.size(),
              profileCategories().size());
  for (const auto& c : profileCategories()) {
    int count = 0;
    for (const auto& p : profiles) count += p.categoryId == c.id;
    std::printf("  %-12s %-38s %2d radios\n", c.id.c_str(), c.name.c_str(), count);
    if (count == 0) fail("empty category " + c.id);
  }
  for (const auto& p : profiles) {
    bool catOk = false;
    for (const auto& c : profileCategories()) catOk |= c.id == p.categoryId;
    if (!catOk) fail("profile " + p.id + " has unknown category");
    if (p.description.empty() || p.name.empty()) fail("profile " + p.id + " lacks a name or description");
    if (!findProfile(p.id)) fail("findProfile failed for " + p.id);
  }

  // ---- 0. catalog: ids and the Type -> Brand -> Model menus ----
  std::printf("\n0. Catalog: ids, the Type -> Brand -> Model menus, eras, descriptions\n");
  {
    std::set<std::string> ids;
    std::map<std::string, int> menuKeys;
    std::map<std::string, std::set<std::string>> brandsByType;
    std::map<std::string, int> familySize;
    int generic = 0, branded = 0, researched = 0;
    for (size_t i = 0; i < defs.size(); ++i) {
      const RadioProfileInfo& I = defs[i].info;
      if (!ids.insert(I.id).second) fail("duplicate id " + I.id);
      if (I.id.empty() || I.id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos)
        fail("id must be lower-case letters, digits and hyphens: " + I.id);
      if (I.id == kOriginalProfileId) continue;
      if (I.model.empty()) fail(I.id + ": no model name");
      if (menuKeys[I.categoryId + "|" + I.brand + "|" + I.model]++)
        fail(I.id + ": another radio has the same type, brand and model (" + I.brand + " " + I.model + ")");
      // A researched model with no known year has no era (the menus then show none); any era has a year.
      if (!I.era.empty() ? dsp::eraYear(I.era) == 0 : !defs[i].researched) fail(I.id + ": era without a year: " + I.era);
      if (defs[i].researched && I.description.rfind("Modeled on the ", 0) != 0)
        fail(I.id + ": description must start \"Modeled on the\"");
      if (I.brand.empty()) {
        ++generic;
      } else {
        ++branded;
        brandsByType[I.categoryId].insert(I.brand);
      }
      researched += defs[i].researched;
      if (!defs[i].family.empty()) ++familySize[defs[i].family];
    }
    {
      size_t nRows = 0;
      const dsp::ModelRow* rows = dsp::modelRows(nRows);
      std::map<std::string, std::pair<std::string, int>> famInfo;  // brand + family -> (type, salt)
      for (size_t r = 0; r < nRows; ++r) {
        std::string errs;
        dsp::voiceModel(rows[r], &errs);
        if (!errs.empty()) fail(std::string(rows[r].id) + ": unknown voice words: " + errs);
        if (!rows[r].family || !*rows[r].family) continue;
        const std::string key = std::string(rows[r].brand) + " " + rows[r].family;
        auto it = famInfo.find(key);
        if (it == famInfo.end()) {
          famInfo[key] = {rows[r].type, rows[r].salt};
        } else {
          if (it->second.first != rows[r].type) fail(std::string(rows[r].id) + ": family " + key + " spans two types");
          if (it->second.second != rows[r].salt) fail(std::string(rows[r].id) + ": family " + key + " has two salts");
        }
      }
    }
    int inFamilies = 0;
    for (const auto& f : familySize) inFamilies += f.second;
    std::printf("  %zu radios: %d typical radios of their era, %d modeled on real brands and models (%d voiced from\n"
                "  researched facts; %zu families with %d models)\n",
                defs.size() - 1, generic, branded, researched, familySize.size(), inFamilies);
    for (const auto& c : profileCategories()) {
      if (c.id == "original") continue;
      int n = 0;
      for (const auto& p : profiles) n += p.categoryId == c.id;
      std::printf("  %-12s %3d radios, %2zu brands\n", c.id.c_str(), n, brandsByType[c.id].size());
    }
  }

  // ---- loudness calibration table ----
  std::printf("\nLoudness calibration: the precomputed table (dsp_caltable.h) against measuring now\n");
  {
    const auto variants = dsp::calibrationVariants();
    int missing = 0, stale = 0, listed = 0;
    double cpu48 = 0, worstDb = 0;
    for (int rate : dsp::kCalTableRates) {
      std::vector<dsp::CalValue> meas(variants.size()), tab(variants.size());
      std::vector<char> have(variants.size(), 0);
      std::vector<double> cpu(variants.size(), 0.0);
      // Every entry must be there; a sample (every 3rd at 48 kHz, every 6th at 44.1 kHz) is measured again.
      const size_t every = rate == 48000 ? 3 : 6;
      std::vector<char> sampled(variants.size(), 0);
      parallelFor(variants.size(), [&](size_t i) {
        have[i] = dsp::tableCalibration(variants[i].first, rate, variants[i].second, tab[i]);
        if (i % every != 0 && variants.size() > 200) return;
        sampled[i] = 1;
        const double c0 = threadCpuSec();
        meas[i] = dsp::measureRadioCalibration(variants[i].first, rate, variants[i].second);
        cpu[i] = threadCpuSec() - c0;
      });
      size_t nSampled = 0;
      double cpuSampled = 0;
      for (size_t i = 0; i < variants.size(); ++i)
        if (sampled[i]) {
          ++nSampled;
          cpuSampled += cpu[i];
        }
      if (rate == 48000) cpu48 = cpuSampled * double(variants.size()) / double(std::max<size_t>(1, nSampled));
      for (size_t i = 0; i < variants.size(); ++i) {
        const std::string& id = defs[size_t(variants[i].first)].info.id;
        if (!have[i]) {
          ++missing;
          if (listed++ < 8)
            std::printf("  not in the table: %s at %d Hz%s\n", id.c_str(), rate, variants[i].second ? " (HD2)" : "");
          continue;
        }
        if (!sampled[i]) continue;
        const double dMk = 20.0 * std::log10(std::max(1e-9f, meas[i].makeup) / std::max(1e-9f, tab[i].makeup));
        worstDb = std::max(worstDb, std::fabs(dMk));
        if (std::fabs(dMk) > 0.05 || std::fabs(meas[i].sRef - tab[i].sRef) > 0.05f ||
            std::fabs(meas[i].alpha - tab[i].alpha) > 0.02f) {
          ++stale;
          if (listed++ < 8)
            std::printf("  out of date: %s at %d Hz%s (makeup %+.2f dB)\n", id.c_str(), rate,
                        variants[i].second ? " (HD2)" : "", dMk);
        }
      }
    }
    std::printf("  %zu calibrations per sample rate (radios plus HD2 variants); table: %d missing, %d out of date in a\n"
                "  sample measured again (largest difference %.3f dB). Measuring them all at 48 kHz would take %.1f s\n"
                "  of one core; with the table, selecting a radio measures nothing.\n",
                variants.size(), missing, stale, worstDb, cpu48);
    if (missing || stale) fail("calibration table out of date: run make dsp-caltable");
  }

  // ---- material ----
  std::printf("\nMaking test audio (synthesized music; speech rendered to a file with the Alex voice)...\n");
  const Audio music = makeMusic(48000, 12.0f);
  const Audio speech = makeSpeech(dir);
  const Audio mix = speech.s.empty() ? music : makeRadioMix(music, speech, 12.0f);
  writeWav(dir + "/test_mix.wav", mix.s.data(), mix.frames(), mix.rate);

  // Selecting every radio once at 48 kHz: instant when the table covers them (else they are measured).
  {
    const auto t0 = std::chrono::steady_clock::now();
    RadioDsp warm(48000);
    for (const auto& p : profiles) {
      DspSettings s;
      s.profileId = p.id;
      warm.setSettings(s);
    }
    std::printf("  selecting every radio once at 48 kHz: %.3f s\n",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  }

  // ---- 1. every profile: finite, peak, loudness, CPU ----
  std::printf("\n1. Every radio at its default knobs, 48 kHz. Loudness vs. the original (K-weighted dB) for the\n"
              "   12 s test (speech over music, then music), for speech alone, and for music alone.\n");
  std::printf("  (CPU: rough while all cores are busy; the heaviest radios are measured again on their own.)\n");
  std::printf("  %-24s %-26s %7s %7s %7s %7s %7s\n", "radio", "band", "test", "speech", "music", "peak", "CPU %");
  const size_t skip = size_t(mix.rate / 2);
  const Stats orig = measure(mix.s.data(), mix.frames(), mix.rate, skip);
  const Stats origSp = speech.s.empty() ? orig : measure(speech.s.data(), speech.frames(), speech.rate, skip);
  const Stats origMu = measure(music.s.data(), music.frames(), music.rate, skip);
  double worstCpu = 0, sumCpu = 0, worstDelta = 0, worstOther = 0;
  int warnCount = 0;
  std::string worstCpuId, worstDeltaId, worstOtherId;
  std::vector<std::vector<double>> spectra;
  std::vector<double> widths, floors;
  // Every radio in parallel: the 12 s test, speech and music alone, and 30 s of silence (noise floor).
  struct RadioRun {
    double delta = 0, dSp = 0, dMu = 0, pct = 0, width = 0, floor = 0, silenceSec = 0;
    bool alone = false;  // CPU measured again on its own
    float peak = 0;
    size_t bad = 0, silenceBad = 0;
    std::vector<double> spectrum;
  };
  std::vector<RadioRun> runs(profiles.size());
  const auto tRuns = std::chrono::steady_clock::now();
  parallelFor(profiles.size(), [&](size_t i) {
    const auto& p = profiles[i];
    RadioRun& r = runs[i];
    double cpu = 0;
    const std::vector<float> out = render(mix, p.id, Adjustments(), 512, &cpu);
    const Stats st = measure(out.data(), mix.frames(), mix.rate, skip);
    r.delta = st.loudness - orig.loudness;
    r.peak = st.peak;
    r.bad = st.bad;
    if (!speech.s.empty()) {
      const std::vector<float> o2 = render(speech, p.id, Adjustments(), 512, nullptr);
      r.dSp = measure(o2.data(), speech.frames(), speech.rate, skip).loudness - origSp.loudness;
    }
    {
      const std::vector<float> o3 = render(music, p.id, Adjustments(), 512, nullptr);
      r.dMu = measure(o3.data(), music.frames(), music.rate, skip).loudness - origMu.loudness;
    }
    r.pct = 100.0 * cpu / (double(mix.frames()) / mix.rate);
    r.spectrum = bandSpectrum(out.data() + skip * 2, mix.frames() - skip, mix.rate);
    r.width = widthDb(out.data() + skip * 2, mix.frames() - skip);
    if (allWavs || !defs[i].researched) {
      const size_t keep = std::min(mix.frames(), size_t(4 * mix.rate));
      writeWav(dir + "/profiles/" + p.id + ".wav", out.data(), keep, mix.rate);
    }
    // Silence: 12 s (30 s for digital radios, whose rare dropouts change their background a lot).
    RadioDsp d2(48000);
    DspSettings s2;
    s2.profileId = p.id;
    d2.setSettings(s2);
    const bool digital = defs[i].p.codec != dsp::Codec::None || p.band == Band::HD;
    std::vector<float> z(size_t(48000) * 2 * (digital ? 30 : 12), 0.0f);
    const double c0 = threadCpuSec();
    for (size_t off = 0; off < z.size() / 2; off += 512) d2.process(z.data() + off * 2, 512);
    r.silenceSec = (threadCpuSec() - c0) * 30.0 / (digital ? 30.0 : 12.0);  // per 30 s
    r.silenceBad = measure(z.data(), z.size() / 2, 48000, 0).bad;
    r.floor = rmsDb(z.data() + 48000 * 2, z.size() / 2 - 48000);
  });
  const double runsSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - tRuns).count();
  // The heaviest radios again, one at a time on this thread, for true CPU figures.
  {
    std::vector<size_t> order(profiles.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return runs[x].pct > runs[y].pct; });
    for (size_t k = 0; k < order.size() && k < 12; ++k) {
      double cpu = 0;
      render(mix, profiles[order[k]].id, Adjustments(), 512, &cpu);
      runs[order[k]].pct = 100.0 * cpu / (double(mix.frames()) / mix.rate);
      runs[order[k]].alone = true;
    }
  }
  struct TypeSum {
    int n = 0;
    double lo = 1e9, hi = -1e9, cpu = 0;
  };
  std::map<std::string, TypeSum> researchedSum;
  for (size_t i = 0; i < profiles.size(); ++i) {
    const auto& p = profiles[i];
    const RadioRun& r = runs[i];
    const double delta = r.delta, dSp = r.dSp, dMu = r.dMu, pct = r.pct;
    const bool warn = std::fabs(dSp) > 3.0 || std::fabs(dMu) > 3.0;
    warnCount += warn;
    const bool bad = r.bad || r.peak > 1.0f || std::fabs(delta) > 2.0;
    if (defs[i].researched) {
      TypeSum& t = researchedSum[p.categoryId];
      ++t.n;
      t.lo = std::min(t.lo, delta);
      t.hi = std::max(t.hi, delta);
      t.cpu = std::max(t.cpu, pct);
    }
    if (!defs[i].researched || warn || bad)
      std::printf("  %-24s %-26s %+7.2f %+7.2f %+7.2f %7.3f %7.2f%s\n", p.id.c_str(), bandName(p.band), delta, dSp, dMu,
                  r.peak, pct, warn ? "  (speech or music > 3 dB off)" : "");
    if (r.bad) fail(p.id + ": NaN/Inf in output");
    if (r.peak > 1.0f) fail(p.id + ": peak above 1.0");
    if (std::fabs(delta) > 2.0) fail(p.id + ": loudness off by more than 2 dB");
    sumCpu += pct;
    if (r.alone && pct > worstCpu) {
      worstCpu = pct;
      worstCpuId = p.id;
    }
    if (std::fabs(delta) > std::fabs(worstDelta)) {
      worstDelta = delta;
      worstDeltaId = p.id;
    }
    for (double d : {dSp, dMu})
      if (std::fabs(d) > std::fabs(worstOther)) {
        worstOther = d;
        worstOtherId = p.id;
      }
    spectra.push_back(r.spectrum);
    widths.push_back(r.width);
    floors.push_back(r.floor);
  }
  if (!researchedSum.empty()) {
    std::printf("  researched models (listed above only when something is off):\n");
    for (const auto& t : researchedSum)
      std::printf("    %-12s %4d models, test loudness %+.2f .. %+.2f dB, heaviest %.2f%% CPU\n", t.first.c_str(),
                  t.second.n, t.second.lo, t.second.hi, t.second.cpu);
  }
  std::printf("  (%zu radios checked in %.1f s on all cores)\n", profiles.size(), runsSec);
  std::printf("  CPU: average %.2f%%, heaviest %s %.2f%% of one core\n", sumCpu / double(profiles.size()),
              worstCpuId.c_str(), worstCpu);
  std::printf("  loudness: largest test difference %s %+.2f dB; largest speech-or-music difference %s %+.2f dB;"
              " %d radio%s beyond 3 dB on speech or music alone\n",
              worstDeltaId.c_str(), worstDelta, worstOtherId.c_str(), worstOther, warnCount, warnCount == 1 ? "" : "s");
  if (worstCpu > 5.0) fail("CPU above 5% of one core");

  // ---- 2. bit-exact passthrough ----
  std::printf("\n2. Original and bypass are bit-exact\n");
  {
    const std::vector<float> o = render(mix, "original", Adjustments(), 333, nullptr);
    const bool same1 = std::memcmp(o.data(), mix.s.data(), o.size() * sizeof(float)) == 0;
    const std::vector<float> b = render(mix, "cathedral-1932", Adjustments(), 333, nullptr, true);
    const bool same2 = std::memcmp(b.data(), mix.s.data(), b.size() * sizeof(float)) == 0;
    // A radio, then back to the original while playing: bit-exact again once the change is over.
    RadioDsp dsp(48000);
    DspSettings s;
    s.profileId = "boombox-1983";
    dsp.setSettings(s);
    std::vector<float> out = mix.s;
    const size_t sw = size_t(2 * mix.rate), check = size_t(3 * mix.rate);
    for (size_t off = 0; off < mix.frames(); off += 256) {
      if (off == sw) {
        s.profileId = "original";
        dsp.setSettings(s);
      }
      dsp.process(out.data() + off * 2, int(std::min<size_t>(256, mix.frames() - off)));
    }
    const bool same3 =
        std::memcmp(out.data() + check * 2, mix.s.data() + check * 2, (mix.s.size() - check * 2) * sizeof(float)) == 0;
    std::printf("  original: %s; bypass on a radio: %s; back to original while playing: %s\n",
                same1 ? "identical" : "DIFFERENT", same2 ? "identical" : "DIFFERENT", same3 ? "identical" : "DIFFERENT");
    if (!same1 || !same2 || !same3) fail("passthrough not bit-exact");
  }

  // ---- 3. live switches (clicks) ----
  std::printf("\n3. Live changes while playing (largest sample jump near the change vs. elsewhere)\n");
  {
    struct Change {
      const char* name;
      const char* from;
      const char* to;
      Adjustments a1, a2;
      bool bypass2;
      int hd1 = 0, hd2 = 0;  // DspSettings::hdChannel before and after
      bool bypass1 = false;
    };
    Adjustments toneDark, toneBright, weak, hall, dead, bassCut, bassBoost, noisy, driven;
    toneDark.tone = -1;
    toneBright.tone = 1;
    weak.reception = 0.0f;
    hall.room = int(Room::Hall);
    dead.battery = 2;
    bassCut.bass = -1;
    bassBoost.bass = 1;
    noisy.noise = 1;
    driven.drive = 1;
    const Change changes[] = {
        {"original -> cathedral", "original", "cathedral-1932", {}, {}, false},
        {"cathedral -> pocket", "cathedral-1932", "pocket-1957", {}, {}, false},
        {"pocket -> HD subchannel", "pocket-1957", "hd-subchannel", {}, {}, false},
        {"HD sub -> DAB+", "hd-subchannel", "dab-plus", {}, {}, false},
        {"car 1957 -> smart speaker", "car-1957", "smart-speaker", {}, {}, false},
        {"smart speaker -> original", "smart-speaker", "original", {}, {}, false},
        {"boombox: bypass on", "boombox-1983", "boombox-1983", {}, {}, true},
        {"receiver: tone dark->bright", "receiver-1977", "receiver-1977", toneDark, toneBright, false},
        {"pocket: bass cut->boost", "pocket-1957", "pocket-1957", bassCut, bassBoost, false},
        {"cathedral: noise up", "cathedral-1932", "cathedral-1932", {}, noisy, false},
        {"boombox: drive up", "boombox-1983", "boombox-1983", {}, driven, false},
        {"console: room -> hall", "console-1938", "console-1938", {}, hall, false},
        {"world band: reception 0", "world-band-1985", "world-band-1985", {}, weak, false},
        {"smart speaker: weak network", "smart-speaker", "smart-speaker", {}, weak, false},
        {"boombox: battery dead", "boombox-1983", "boombox-1983", {}, dead, false},
        {"HD tabletop: HD1 -> HD2", "hd-tabletop", "hd-tabletop", {}, {}, false, 0, 2},
        {"Polk I-Sonic HD2 -> Sony XDR HD1", "polk-i-sonic", "sony-xdr-f1hd", {}, {}, false, 2, 0},
        {"Motorola tube car -> Cobra CB", "motorola-tube-car", "cobra-29", {}, {}, false},
        {"Cobra CB -> Icom SSB", "cobra-29", "icom-ic7300", {}, {}, false},
        {"Baofeng -> Sony ICF-2010", "baofeng-uv5r", "sony-icf2010", {}, {}, false},
        {"Icom IC-7300: reception 0", "icom-ic7300", "icom-ic7300", {}, weak, false},
        {"Talkabout: reception 0", "motorola-talkabout", "motorola-talkabout", {}, weak, false},
        {"Sharp GF-777: drive up", "sharp-gf-777", "sharp-gf-777", {}, driven, false},
        {"smart speaker: bypass off", "smart-speaker", "smart-speaker", {}, {}, false, 0, 0, true},
        {"DAB+: bypass off", "dab-plus", "dab-plus", {}, {}, false, 0, 0, true},
        {"original -> HD tabletop", "original", "hd-tabletop", {}, {}, false},
    };
    for (const auto& c : changes) {
      RadioDsp dsp(48000);
      DspSettings s;
      s.profileId = c.from;
      s.adj = c.a1;
      s.hdChannel = c.hd1;
      s.bypass = c.bypass1;
      dsp.setSettings(s);
      std::vector<float> out = mix.s;
      const size_t sw = size_t(4 * mix.rate);
      for (size_t off = 0; off < mix.frames(); off += 64) {
        if (off == sw) {
          DspSettings s2;
          s2.profileId = c.to;
          s2.adj = c.a2;
          s2.bypass = c.bypass2;
          s2.hdChannel = c.hd2;
          dsp.setSettings(s2);
        }
        dsp.process(out.data() + off * 2, int(std::min<size_t>(64, mix.frames() - off)));
      }
      const float before = maxJump(out.data(), sw - size_t(mix.rate), sw - 64);
      const float after = maxJump(out.data(), sw + size_t(mix.rate) / 2, sw + size_t(mix.rate) * 3 / 2);
      const float at = maxJump(out.data(), sw - 64, sw + size_t(mix.rate) / 10);
      const Stats st = measure(out.data(), mix.frames(), mix.rate, 0);
      const float ref = std::max(before, after);
      const bool click = at > 1.6f * ref + 0.05f;
      std::printf("  %-30s jump near change %.3f, elsewhere %.3f %s\n", c.name, at, ref, click ? "<- CLICK?" : "ok");
      if (st.bad || st.peak > 1.0f) fail(std::string(c.name) + ": bad output");
      if (click) fail(std::string(c.name) + ": click at the change");
    }
  }

  // ---- 3b. switching through every radio ----
  std::printf("\n3b. Switching through all %zu radios while playing a steady chord at perfect reception (0.6 s each;\n"
              "    8 runs side by side)\n",
              profiles.size());
  {
    const size_t per = size_t(0.6 * 48000), N = profiles.size(), runsN = 8;
    struct Sw {
      size_t idx;
      float at, ref;
    };
    std::vector<std::vector<Sw>> res(runsN);
    std::vector<double> setMs(runsN, 0.0);
    std::vector<size_t> badN(runsN, 0);
    std::vector<float> peaks(runsN, 0.0f);
    parallelFor(runsN, [&](size_t c) {
      const size_t a = N * c / runsN, b = N * (c + 1) / runsN;
      if (b <= a) return;
      RadioDsp dsp(48000);
      // A steady chord (no drums or speech, whose own transients would hide or fake a click).
      std::vector<float> out((b - a) * per * 2);
      for (size_t k = 0; k < (b - a) * per; ++k) {
        const double t = double(a * per + k) / 48000.0;
        const double v = 0.12 * std::sin(2 * dsp::kPi * 196.0 * t) + 0.1 * std::sin(2 * dsp::kPi * 247.0 * t) +
                         0.08 * std::sin(2 * dsp::kPi * 294.0 * t) + 0.05 * std::sin(2 * dsp::kPi * 1175.0 * t);
        out[2 * k] = float(v);
        out[2 * k + 1] = float(0.9 * v);
      }
      for (size_t i = a; i < b; ++i) {
        DspSettings st;
        st.profileId = profiles[i].id;
        st.adj.reception = 1.0f;
        const auto t0 = std::chrono::steady_clock::now();
        dsp.setSettings(st);
        setMs[c] = std::max(setMs[c],
                            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        const size_t off0 = (i - a) * per;
        for (size_t off = off0; off < off0 + per; off += 64) dsp.process(out.data() + off * 2, 64);
      }
      const Stats st = measure(out.data(), out.size() / 2, 48000, 0);
      badN[c] = st.bad;
      peaks[c] = st.peak;
      for (size_t i = a + 1; i < b; ++i) {
        const size_t sw = (i - a) * per;
        const float before = maxJump(out.data(), sw - size_t(0.25 * 48000), sw - 64);
        const float at = maxJump(out.data(), sw - 64, sw + size_t(0.06 * 48000));
        const float after = maxJump(out.data(), sw + size_t(0.1 * 48000), sw + size_t(0.55 * 48000));
        res[c].push_back({i, at, std::max(before, after)});
      }
    });
    size_t switches = 0, clicks = 0;
    double worstRatio = 0, worstSet = 0;
    std::string worstPair;
    for (size_t c = 0; c < runsN; ++c) {
      worstSet = std::max(worstSet, setMs[c]);
      if (badN[c] || peaks[c] > 1.0f) fail("bad output while switching through the radios");
      for (const Sw& w : res[c]) {
        ++switches;
        const double ratio = w.at / (1.6 * w.ref + 0.05);
        if (ratio > worstRatio) {
          worstRatio = ratio;
          worstPair = profiles[w.idx - 1].id + " -> " + profiles[w.idx].id;
        }
        if (ratio > 1.0) {
          ++clicks;
          if (clicks <= 10)
            std::printf("  click? %s -> %s: jump %.3f near the change, %.3f elsewhere\n",
                        profiles[w.idx - 1].id.c_str(), profiles[w.idx].id.c_str(), w.at, w.ref);
        }
      }
    }
    std::printf("  %zu changes, %zu with a click; closest to the limit: %s (%.0f%% of it).\n"
                "  Longest time to select a radio (setSettings): %.2f ms\n",
                switches, clicks, worstPair.c_str(), 100.0 * worstRatio, worstSet);
    if (clicks) fail("clicks when switching between radios");
    if (worstSet > 20.0) fail("selecting a radio took longer than 20 ms (calibration table out of date?)");
  }

  // ---- 4. knobs ----
  std::printf("\n4. Every knob is audible: level of (knob turned - default) relative to the default output, dB\n"
              "   (about -30 dB or above is clearly audible; 6 s of the test audio)\n");
  {
    struct Knob {
      const char* name;
      Adjustments adj;
      bool batteryOnly;
    };
    std::vector<Knob> knobs;
    auto add = [&](const char* name, void (*set)(Adjustments&), bool batt = false) {
      Adjustments a;
      set(a);
      knobs.push_back({name, a, batt});
    };
    add("recep.3", [](Adjustments& a) { a.reception = 0.3f; });
    add("tone-1", [](Adjustments& a) { a.tone = -1; });
    add("tone+1", [](Adjustments& a) { a.tone = 1; });
    add("bass-1", [](Adjustments& a) { a.bass = -1; });
    add("bass+1", [](Adjustments& a) { a.bass = 1; });
    add("noise+1", [](Adjustments& a) { a.noise = 1; });
    add("drive+1", [](Adjustments& a) { a.drive = 1; });
    add("drive-1", [](Adjustments& a) { a.drive = -1; });
    add("hall", [](Adjustments& a) { a.room = int(Room::Hall); });
    add("batt.dead", [](Adjustments& a) { a.battery = 2; }, true);
    const char* ids[] = {"crystal-set-1922",  "cathedral-1932",   "pocket-1957",     "flip-clock-1972", "boombox-1983",
                         "noaa-desktop",      "car-1978",         "receiver-1977",   "hd-tabletop",     "dab-plus",
                         "world-band-1985",   "smart-speaker",    "phone-speaker",   "regency-tr1",     "ge-superadio",
                         "motorola-tube-car", "radiosophy-hd100", "xm-skyfi",        "sony-icf2010",    "cobra-29",
                         "icom-ic7300",       "baofeng-uv5r",     "jbl-flip"};
    const Audio clip = slice(mix, 6.0);
    std::printf("  %-18s", "radio");
    for (const auto& k : knobs) std::printf(" %9s", k.name);
    std::printf("\n");
    double quietest = 0;
    std::string quietestName;
    for (const char* id : ids) {
      const RadioProfileInfo* info = findProfile(id);
      const std::vector<float> ref = render(clip, id, Adjustments(), 512, nullptr);
      std::printf("  %-18s", id);
      for (const auto& k : knobs) {
        if (k.batteryOnly && !info->batteryPowered) {
          std::printf(" %9s", "-");
          continue;
        }
        const std::vector<float> o = render(clip, id, k.adj, 512, nullptr);
        const double d = diffDb(o, ref, size_t(clip.rate));
        std::printf(" %9.1f", d);
        if (d < quietest || quietestName.empty()) {
          quietest = d;
          quietestName = std::string(id) + " " + k.name;
        }
        if (d < -40.0) fail(std::string(id) + ": knob " + k.name + " is not audible");
      }
      std::printf("\n");
    }
    std::printf("  smallest change: %s at %.1f dB\n", quietestName.c_str(), quietest);
  }

  // ---- 5. reception sweeps ----
  std::printf("\n5. Reception swept from perfect to none over 20 s\n");
  std::printf("  %-24s %10s %10s %8s %8s\n", "radio", "RMS start", "RMS end", "meter1", "meter0");
  {
    const char* ids[] = {"cathedral-1932",       "world-band-1985",  "longwave",           "car-1968",
                         "boombox-1983",         "noaa-desktop",     "scanner",            "hd-tabletop",
                         "hd-subchannel",        "hd-portable",      "dab-plus",           "car-satellite",
                         "bluetooth-mini",       "dsp-pocket-shortwave", "smart-speaker",  "zenith-trans-oceanic",
                         "sony-icf2010",         "cobra-29",         "icom-ic7300",        "motorola-talkabout",
                         "insignia-ns-hd01",     "sony-xdr-f1hd",    "xm-skyfi",           "motorola-tube-car"};
    for (const char* id : ids) {
      RadioDsp dsp(48000);
      DspSettings s;
      s.profileId = id;
      s.adj.reception = 1.0f;
      dsp.setSettings(s);
      const size_t total = size_t(20 * mix.rate);
      std::vector<float> out(total * 2);
      for (size_t i = 0; i < total; ++i) {
        const size_t j = i % mix.frames();
        out[2 * i] = mix.s[2 * j];
        out[2 * i + 1] = mix.s[2 * j + 1];
      }
      float meterStart = 0, meterEnd = 0;
      const size_t step = size_t(mix.rate / 10);
      for (size_t off = 0; off < total; off += step) {
        s.adj.reception = 1.0f - float(off) / float(total);
        dsp.setSettings(s);
        dsp.process(out.data() + off * 2, int(std::min(step, total - off)));
        if (off == size_t(mix.rate)) meterStart = dsp.signalMeter();
        meterEnd = dsp.signalMeter();
      }
      const Stats st = measure(out.data(), total, mix.rate, 0);
      const double r0 = rmsDb(out.data() + size_t(mix.rate) * 2, size_t(2 * mix.rate));
      const double r1 = rmsDb(out.data() + (total - size_t(2 * mix.rate)) * 2, size_t(2 * mix.rate));
      std::printf("  %-24s %10.1f %10.1f %8.2f %8.2f\n", id, r0, r1, meterStart, meterEnd);
      if (st.bad || st.peak > 1.0f) fail(std::string(id) + ": bad output in reception sweep");
      if (!std::strcmp(id, "world-band-1985") || !std::strcmp(id, "hd-portable") || !std::strcmp(id, "car-1968") ||
          !std::strcmp(id, "zenith-trans-oceanic") || !std::strcmp(id, "sony-icf2010") || !std::strcmp(id, "cobra-29") ||
          !std::strcmp(id, "icom-ic7300"))
        writeWav(dir + "/sweep_" + id + ".wav", out.data(), total, mix.rate);
    }
  }

  // ---- 6. tuning sounds ----
  std::printf("\n6. Between-stations sound (silent input, tuning = 1)\n");
  {
    const char* ids[] = {"cathedral-1932", "world-band-1985", "longwave",      "boombox-1983",      "flip-clock-1972",
                         "noaa-desktop",   "scanner",         "hd-tabletop",   "dab-plus",          "car-satellite",
                         "sony-icf2010",   "cobra-29",        "icom-ic7300",   "motorola-talkabout", "kenwood-hd-head",
                         "smart-speaker",  "original"};
    std::vector<float> tuneTour;
    for (const char* id : ids) {
      RadioDsp dsp(48000);
      DspSettings s;
      s.profileId = id;
      dsp.setSettings(s);
      dsp.setTuning(1.0f);
      const size_t total = size_t(3 * 48000);
      std::vector<float> out(total * 2, 0.0f);
      for (size_t off = 0; off < total; off += 480) dsp.process(out.data() + off * 2, 480);
      const Stats st = measure(out.data(), total, 48000, 0);
      const double r = rmsDb(out.data() + 48000 * 2, 2 * 48000);
      std::printf("  %-24s %7.1f dBFS RMS, peak %.3f\n", id, r, st.peak);
      if (st.bad || st.peak > 1.0f) fail(std::string(id) + ": bad tuning output");
      const bool silentOk = !std::strcmp(id, "original") || !std::strcmp(id, "smart-speaker");
      if (!silentOk && r > -16.0) fail(std::string(id) + ": tuning sound too loud");
      tuneTour.insert(tuneTour.end(), out.begin(), out.begin() + 2 * 48000 * 2);
    }
    writeWav(dir + "/tuning.wav", tuneTour.data(), tuneTour.size() / 2, 48000);
  }

  // ---- 7. sample rates ----
  std::printf("\n7. Other sample rates (music only, 4 s)\n");
  {
    const int rates[] = {22050, 44100, 96000, 192000};
    const char* ids[] = {"hd-subchannel", "dab-plus", "world-band-1985", "car-1978",          "console-1938",
                         "bluetooth-mini", "icom-ic7300", "cobra-29",       "radiosophy-hd100",  "motorola-tube-car"};
    for (int rate : rates) {
      const Audio m = makeMusic(rate, 4.0f);
      const Stats o = measure(m.s.data(), m.frames(), rate, size_t(rate / 2));
      double worst = 0, worstLoud = 0;
      for (const char* id : ids) {
        double cpu = 0;
        const std::vector<float> out = render(m, id, Adjustments(), 1024, &cpu);
        const Stats st = measure(out.data(), m.frames(), rate, size_t(rate / 2));
        worst = std::max(worst, 100.0 * cpu / 4.0);
        if (std::fabs(st.loudness - o.loudness) > std::fabs(worstLoud)) worstLoud = st.loudness - o.loudness;
        if (st.bad || st.peak > 1.0f) fail(std::string(id) + " at " + std::to_string(rate) + " Hz: bad output");
      }
      std::printf("  %6d Hz: ok, heaviest %.2f%% CPU, largest loudness difference %+.2f dB\n", rate, worst, worstLoud);
    }
  }

  // ---- 8. long run and silence ----
  std::printf("\n8. Long run: 10 minutes through %s at weak reception, then silence through every radio\n",
              worstCpuId.c_str());
  {
    RadioDsp dsp(48000);
    DspSettings s;
    s.profileId = worstCpuId;
    s.adj.reception = 0.3f;
    dsp.setSettings(s);
    std::vector<float> blk(1024 * 2);
    size_t pos = 0, bad = 0;
    float peak = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t done = 0; done < size_t(600 * 48000); done += 1024) {
      for (size_t i = 0; i < 1024; ++i, pos = (pos + 1) % mix.frames()) {
        blk[2 * i] = mix.s[2 * pos];
        blk[2 * i + 1] = mix.s[2 * pos + 1];
      }
      dsp.process(blk.data(), 1024);
      for (float v : blk) {
        if (!std::isfinite(v)) ++bad;
        peak = std::max(peak, std::fabs(v));
      }
    }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  10 min processed in %.2f s, peak %.3f, bad samples %zu\n", sec, peak, bad);
    if (bad || peak > 1.0f) fail("long run produced bad output");

    double worstSilence = 0;
    std::string worstSilenceId;
    for (size_t i = 0; i < profiles.size(); ++i) {
      if (runs[i].silenceBad) fail(profiles[i].id + ": NaN on silence");
      if (runs[i].silenceSec > worstSilence) {
        worstSilence = runs[i].silenceSec;
        worstSilenceId = profiles[i].id;
      }
    }
    std::printf("  30 s of silence through every radio: slowest %s %.3f s (no denormal stalls if well under 1 s)\n",
                worstSilenceId.c_str(), worstSilence);
    if (worstSilence > 1.5) fail("silence processing suspiciously slow (denormals?)");
  }

  if (!dumpPath.empty()) {  // per radio: room, noise, width, measured and analytic 1/3-octave spectra
    FILE* f = std::fopen(dumpPath.c_str(), "w");
    for (size_t i = 0; f && i < profiles.size(); ++i) {
      std::fprintf(f, "%s %d %.3f %.3f %.6f %.6f %.3f %.3f %.3f %.0f %.0f %.2f", profiles[i].id.c_str(),
                   int(profiles[i].defaultRoom), floors[i], widths[i], defs[i].p.staticAmt, defs[i].p.hiss,
                   runs[i].delta, runs[i].dSp, runs[i].dMu, defs[i].p.rxLow, defs[i].p.rxHigh, defs[i].p.agc);
      for (double v : spectra[i]) std::fprintf(f, " %.3f", v);
      for (double v : analyticBands(defs[i].p)) std::fprintf(f, " %.3f", v);
      std::fprintf(f, "\n");
    }
    if (f) std::fclose(f);
  }

  // ---- 9. distinctness ----
  std::printf("\n9. How different the radios are: tone (RMS dB difference of their 1/3-octave spectra), background\n"
              "   noise (dBFS) and stereo width (side/mid dB). Radios of different families must not be alike (within\n"
              "   1.5 dB in tone, 6 dB in noise, 4 dB in width, same room); a family's models must differ measurably\n"
              "   (0.25 dB in tone, 1.5 dB in noise, 1 dB in width, or another room) but may be close.\n");
  {
    struct Pair {
      double d;
      size_t a, b;
    };
    const size_t N = profiles.size();
    std::vector<Pair> close, fam;
    size_t checked = 0;
    for (size_t a = 1; a < N; ++a)
      for (size_t b = a + 1; b < N; ++b) {
        double s2 = 0;
        for (size_t k = 0; k < spectra[a].size(); ++k) s2 += (spectra[a][k] - spectra[b][k]) * (spectra[a][k] - spectra[b][k]);
        const double d = std::sqrt(s2 / double(spectra[a].size()));
        ++checked;
        const bool sameFam = !defs[a].family.empty() && defs[a].family == defs[b].family;
        if (sameFam)
          fam.push_back({d, a, b});
        else if (d < 1.5)
          close.push_back({d, a, b});
      }
    auto byD = [](const Pair& x, const Pair& y) { return x.d < y.d; };
    std::sort(close.begin(), close.end(), byD);
    std::sort(fam.begin(), fam.end(), byD);
    auto widthOf = [&](size_t i) { return std::max(widths[i], -40.0); };
    auto floorOf = [&](size_t i) { return audibleFloor(floors[i]); };
    auto line = [&](const Pair& p, const char* tag) {
      std::printf("  %5.2f dB  %-24s (noise %6.1f, width %6.1f, %-11s) ~ %-24s (noise %6.1f, width %6.1f, %s)%s\n",
                  p.d, profiles[p.a].id.c_str(), floors[p.a], std::max(widths[p.a], -99.0),
                  roomName(profiles[p.a].defaultRoom), profiles[p.b].id.c_str(), floors[p.b],
                  std::max(widths[p.b], -99.0), roomName(profiles[p.b].defaultRoom), tag);
    };
    int similar = 0, listed = 0;
    for (const Pair& p : close) {
      const bool alsoSame = std::fabs(floorOf(p.a) - floorOf(p.b)) < 6.0 && std::fabs(widthOf(p.a) - widthOf(p.b)) < 4.0 &&
                            profiles[p.a].defaultRoom == profiles[p.b].defaultRoom;
      if (alsoSame) ++similar;
      if ((alsoSame && similar <= 40) || listed < 12) {
        ++listed;
        line(p, alsoSame ? "  <- similar" : "");
      }
    }
    if (similar > 40) std::printf("  ... and %d more similar pairs\n", similar - 40);
    int tooClose = 0;
    for (const Pair& p : fam) {
      const bool differs = p.d >= 0.25 || std::fabs(floorOf(p.a) - floorOf(p.b)) >= 1.5 ||
                           std::fabs(widthOf(p.a) - widthOf(p.b)) >= 1.0 ||
                           profiles[p.a].defaultRoom != profiles[p.b].defaultRoom;
      if (!differs) {
        ++tooClose;
        if (tooClose <= 20) line(p, "  <- same family, no measurable difference");
      }
    }
    if (!fam.empty()) {
      std::printf("  closest models within a family:\n");
      for (size_t i = 0; i < fam.size() && i < 4; ++i) line(fam[i], "");
    }
    std::printf("  %zu pairs checked: %d from different families alike; %zu pairs within families, %d without a\n"
                "  measurable difference\n",
                checked, similar, fam.size(), tooClose);
    if (similar) fail("some radios of different families sound alike");
    if (tooClose) fail("some models of one family sound the same");
  }

  // ---- 9b. new salts for researched radios found alike ----
  if (suggestSalts || !fixSaltsPath.empty()) {
    std::printf("\n9b. New salts for researched radios found alike (ranked by a prediction from their filters,\n"
                "    each measured before it is taken)\n");
    const auto t0 = std::chrono::steady_clock::now();
    // A radio measured as section 1 measures it: the test for spectrum, width and loudness, silence for
    // the background.
    auto measureNow = [&](size_t i) {
      Measured m;
      const std::vector<float> out = render(mix, profiles[i].id, Adjustments(), 512, nullptr);
      m.delta = measure(out.data(), mix.frames(), mix.rate, skip).loudness - orig.loudness;
      m.spectrum = bandSpectrum(out.data() + skip * 2, mix.frames() - skip, mix.rate);
      m.width = widthDb(out.data() + skip * 2, mix.frames() - skip);
      RadioDsp d2(48000);
      DspSettings s2;
      s2.profileId = profiles[i].id;
      d2.setSettings(s2);
      const bool digital = defs[i].p.codec != dsp::Codec::None || profiles[i].band == Band::HD;
      std::vector<float> z(size_t(48000) * 2 * (digital ? 30 : 12), 0.0f);
      for (size_t off = 0; off < z.size() / 2; off += 512) d2.process(z.data() + off * 2, 512);
      m.floor = rmsDb(z.data() + 48000 * 2, z.size() / 2 - 48000);
      return m;
    };
    const SaltSearch ss = searchSalts(profiles, defs, spectra, floors, widths, measureNow);
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    for (size_t k = 0; k < ss.log.size() && k < 40; ++k) std::printf("  %s\n", ss.log[k].c_str());
    if (ss.log.size() > 40) std::printf("  ... and %zu more\n", ss.log.size() - 40);
    for (const std::string& u : ss.unresolved)
      std::printf("  hand-voiced radios alike (change one in profiles.cpp): %s\n", u.c_str());
    std::printf("  alike pairs %zu -> %zu, same-family pairs %zu -> %zu (as measured); %zu families or models\n"
                "  changed, %zu rows, %d candidates measured, in %d passes (%.1f s)\n",
                ss.before, ss.after, ss.beforeFam, ss.afterFam, ss.log.size(), ss.changes.size(), ss.measured,
                ss.passes, sec);
    if (!fixSaltsPath.empty()) {
      size_t written = 0;
      if (ss.changes.empty())
        std::printf("  nothing to change in %s\n", fixSaltsPath.c_str());
      else if (writeSalts(fixSaltsPath, ss.changes, written))
        std::printf("  wrote %s: %zu rows changed. Next: make dsp-caltable, then run the demo again.\n",
                    fixSaltsPath.c_str(), written);
      else
        fail("could not write the new salts into " + fixSaltsPath);
    }
  }

  // ---- 10. tour ----
  std::printf("\n10. Tour (4 s each, 0.5 s gaps) -> %s/tour.wav\n", dir.c_str());
  {
    struct T {
      const char* id;
      float reception;
    };
    const T tour[] = {{"original", 0.85f},      {"cathedral-1932", 0.85f}, {"pocket-1957", 0.85f},
                      {"flip-clock-1972", 0.85f}, {"noaa-desktop", 0.85f},   {"car-1957", 0.85f},
                      {"boombox-1983", 0.85f},  {"hd-subchannel", 0.85f},  {"dab-plus", 0.3f},
                      {"world-band-1985", 0.85f}, {"smart-speaker", 0.85f}};
    const size_t clip = size_t(4 * 48000), gap = size_t(48000 / 2);
    std::vector<float> all;
    for (const auto& t : tour) {
      RadioDsp dsp(48000);
      DspSettings s;
      s.profileId = t.id;
      s.adj.reception = t.reception;
      dsp.setSettings(s);
      std::vector<float> pre(size_t(4800) * 2, 0.0f);
      dsp.process(pre.data(), 4800);
      std::vector<float> seg(mix.s.begin(), mix.s.begin() + long(clip * 2));
      for (size_t off = 0; off < clip; off += 512) dsp.process(seg.data() + off * 2, int(std::min<size_t>(512, clip - off)));
      const size_t fadeLen = size_t(48000 / 20);  // last 50 ms fade out
      for (size_t i = 0; i < fadeLen; ++i) {
        const float g = 1.0f - float(i + 1) / float(fadeLen);
        const size_t k = clip - fadeLen + i;
        seg[2 * k] *= g;
        seg[2 * k + 1] *= g;
      }
      all.insert(all.end(), seg.begin(), seg.end());
      all.insert(all.end(), gap * 2, 0.0f);
      std::printf("  %s%s\n", t.id, t.reception < 0.5f ? " (weak signal)" : "");
    }
    writeWav(dir + "/tour.wav", all.data(), all.size() / 2, 48000);
  }
  {
    const char* brands[] = {"atwater-kent-55",  "philco-90",       "regency-tr1",        "sony-tr610",
                            "panasonic-panapet", "ge-clock-radio",  "sony-dream-machine", "ge-superadio",
                            "bose-wave-radio",  "jvc-rc-m90",      "midland-wr120",      "motorola-tube-car",
                            "bose-factory-car", "marantz-2270",    "pioneer-sx1980",     "pure-evoke",
                            "xm-skyfi",         "sony-xdr-f1hd",   "zenith-trans-oceanic", "sony-icf2010",
                            "collins-kwm2",     "cobra-29",        "icom-ic7300",        "baofeng-uv5r",
                            "apple-homepod-mini", "iphone-speaker"};
    const size_t clip = size_t(3 * 48000), gap = size_t(48000 * 3 / 10);
    std::vector<float> all;
    for (const char* id : brands) {
      RadioDsp dsp(48000);
      DspSettings s;
      s.profileId = id;
      dsp.setSettings(s);
      std::vector<float> pre(size_t(4800) * 2, 0.0f);
      dsp.process(pre.data(), 4800);
      std::vector<float> seg(mix.s.begin(), mix.s.begin() + long(clip * 2));
      for (size_t off = 0; off < clip; off += 512) dsp.process(seg.data() + off * 2, int(std::min<size_t>(512, clip - off)));
      const size_t fadeLen = size_t(48000 / 20);
      for (size_t i = 0; i < fadeLen; ++i) {
        const float g = 1.0f - float(i + 1) / float(fadeLen);
        const size_t k = clip - fadeLen + i;
        seg[2 * k] *= g;
        seg[2 * k + 1] *= g;
      }
      all.insert(all.end(), seg.begin(), seg.end());
      all.insert(all.end(), gap * 2, 0.0f);
    }
    writeWav(dir + "/tour_brands.wav", all.data(), all.size() / 2, 48000);
    std::printf("  and %zu brand radios (3 s each) -> %s/tour_brands.wav\n", sizeof(brands) / sizeof(brands[0]),
                dir.c_str());
  }

  // ---- 11. HD Radio acquisition ----
  std::printf("\n11. HD Radio after tuning to a new station (reset): seconds of analog FM before the digital lock\n"
              "    (HD1), and seconds of silence before the first sound on an HD2 sub-channel\n");
  {
    const char* ids[] = {"radiosophy-hd100", "polk-i-sonic",  "boston-recepter-hd", "sony-xdr-f1hd",
                         "insignia-ns-hd01", "hd-tabletop",   "hd-portable",        "sangean-hd-portable",
                         "sangean-hdr18",    "kenwood-hd-head", "car-2022-hd",      "hd-subchannel"};
    const size_t step = 480, total = size_t(14 * 48000);
    std::vector<float> loop(total * 2);
    for (size_t i = 0; i < total; ++i) {
      const size_t j = i % mix.frames();
      loop[2 * i] = mix.s[2 * j];
      loop[2 * i + 1] = mix.s[2 * j + 1];
    }
    std::printf("  %-22s %10s %12s %14s\n", "radio", "HD1 lock", "analog RMS", "HD2 first sound");
    double minLock = 1e9, maxLock = 0;
    for (const char* id : ids) {
      const bool subOnly = !std::strcmp(id, "hd-subchannel");
      double lockT = -1, firstT = -1, anaRms = -200;
      if (!subOnly) {  // HD1: the signal meter jumps when the digital signal locks
        RadioDsp dsp(48000);
        DspSettings s;
        s.profileId = id;
        dsp.setSettings(s);
        std::vector<float> pre(size_t(9600) * 2, 0.0f);
        dsp.process(pre.data(), 9600);
        dsp.reset();
        std::vector<float> out = loop;
        for (size_t off = 0; off < total; off += step) {
          dsp.process(out.data() + off * 2, int(step));
          if (lockT < 0 && dsp.signalMeter() > 0.75f) lockT = double(off + step) / 48000.0;
        }
        if (lockT > 1.0) anaRms = rmsDb(out.data() + size_t(0.5 * 48000) * 2, size_t((lockT - 0.8) * 48000));
        const Stats st = measure(out.data(), total, 48000, 0);
        if (st.bad || st.peak > 1.0f) fail(std::string(id) + ": bad output during HD acquisition");
      }
      {  // HD2: no analog program: silence until the lock
        RadioDsp dsp(48000);
        DspSettings s;
        s.profileId = id;
        s.hdChannel = 2;
        dsp.setSettings(s);
        std::vector<float> pre(size_t(9600) * 2, 0.0f);
        dsp.process(pre.data(), 9600);
        dsp.reset();
        std::vector<float> out = loop;
        double quiet = -200;
        for (size_t off = 0; off < total; off += step) {
          dsp.process(out.data() + off * 2, int(step));
          const double r = rmsDb(out.data() + off * 2, step);
          if (off < size_t(0.5 * 48000)) quiet = std::max(quiet, r);
          if (firstT < 0 && off >= size_t(0.5 * 48000) && r > quiet + 20.0) firstT = double(off) / 48000.0;
        }
        const Stats st = measure(out.data(), total, 48000, 0);
        if (st.bad || st.peak > 1.0f) fail(std::string(id) + ": bad output on HD2");
      }
      if (lockT >= 0) {
        minLock = std::min(minLock, lockT);
        maxLock = std::max(maxLock, lockT);
      }
      std::printf("  %-22s %9s %11s %13.1fs\n", id, lockT >= 0 ? (std::to_string(lockT).substr(0, 4) + "s").c_str() : "-",
                  lockT >= 0 ? (std::to_string(int(std::lround(anaRms))) + " dB").c_str() : "-", firstT);
      if (!subOnly && (lockT < 1.5 || lockT > 10.0)) fail(std::string(id) + ": HD1 lock time out of range");
      if (!subOnly && anaRms < -40.0) fail(std::string(id) + ": no analog sound before the HD1 lock");
      if (firstT < 1.5 || firstT > 11.0) fail(std::string(id) + ": HD2 first sound out of range");
    }
    std::printf("  HD1 lock times from %.1f to %.1f s across the radios\n", minLock, maxLock);
  }

  // ---- 12. DSP noise reduction ----
  std::printf("\n12. Ham transceivers on a weak signal (reception 0.3, silent input): background noise, dBFS RMS\n");
  {
    const char* ids[] = {"heathkit-hw101", "collins-kwm2", "kenwood-ts590", "icom-ic7300"};
    double plain = 0;
    for (int i = 0; i < 4; ++i) {
      RadioDsp dsp(48000);
      DspSettings s;
      s.profileId = ids[i];
      s.adj.reception = 0.3f;
      dsp.setSettings(s);
      std::vector<float> z(size_t(48000) * 2 * 8, 0.0f);
      for (size_t off = 0; off < z.size() / 2; off += 512) dsp.process(z.data() + off * 2, 512);
      const double lvl = rmsDb(z.data() + size_t(3 * 48000) * 2, z.size() / 2 - size_t(3 * 48000));
      if (i < 2) plain += lvl / 2;  // the two without noise reduction
      std::printf("  %-18s %7.1f%s\n", ids[i], lvl, i >= 2 ? "  (DSP noise reduction)" : "");
      if (i >= 2 && lvl > plain - 3.0) fail(std::string(ids[i]) + ": noise reduction not audible");
    }
  }

  // ---- 13. the voicer ----
  std::printf("\n13. The voicer (researched models from their facts), on made-up rows that are not in the catalog\n");
  {
    using namespace dsp;
    auto bands = [](const ProfileParams& p) { return analyticBands(p); };
    auto dist = [](const std::vector<double>& x, const std::vector<double>& y) { return toneDistance(x, y); };
    auto row = [](const char* id, const char* type, const char* brand, const char* model, const char* family,
                  const char* era, unsigned bands, float spk, unsigned char circuit, unsigned char power) {
      ModelRow r{id, type, brand, model, family, era, bands, 0, spk, 1, 0, cabPlastic, power, circuit,
                 0.0f, 0.0f, -1, 0, 0, 0, "", "", "Modeled on the test radio."};
      return r;
    };
    int bad = 0;
    auto check = [&](bool ok, const std::string& what) {
      if (!ok) {
        ++bad;
        fail("voicer: " + what);
      }
    };
    // The same row always sounds the same.
    const ModelRow a = row("t-a", "clock", "Testco", "100A", "100", "1990s", bAM | bFM, 3, ckIC, pwMains);
    check(profileFingerprint(voiceModel(a)) == profileFingerprint(voiceModel(a)), "not deterministic");
    // A family's revisions: measurably different, but close.
    ModelRow b2 = a, c2 = a;
    b2.id = "t-b";
    b2.model = "100B";
    c2.id = "t-c";
    c2.model = "100C";
    const auto sa = bands(voiceModel(a).p), sb = bands(voiceModel(b2).p), sc = bands(voiceModel(c2).p);
    const double dab = dist(sa, sb), dac = dist(sa, sc), dbc = dist(sb, sc);
    std::printf("  a family's revisions differ by %.2f, %.2f and %.2f dB in tone\n", dab, dac, dbc);
    check(std::min(dab, std::min(dac, dbc)) > 0.05, "two revisions identical");
    check(std::max(dab, std::max(dac, dbc)) < 3.5, "revisions too far apart");
    // Families with the same facts: how far apart their signatures put them.
    {
      std::vector<std::vector<double>> sp;
      std::vector<std::string> names(200);
      for (int i = 0; i < 200; ++i) {
        names[size_t(i)] = "F" + std::to_string(i);
        ModelRow r = a;
        r.family = names[size_t(i)].c_str();
        r.model = names[size_t(i)].c_str();
        sp.push_back(bands(voiceModel(r).p));
      }
      std::vector<double> ds;
      for (size_t i = 0; i < sp.size(); ++i)
        for (size_t j = i + 1; j < sp.size(); ++j) ds.push_back(dist(sp[i], sp[j]));
      std::sort(ds.begin(), ds.end());
      size_t under = 0;
      while (under < ds.size() && ds[under] < 1.5) ++under;
      std::printf("  200 families with identical facts: tone differences median %.1f dB, 5%% below %.1f dB,\n"
                  "  %.2f%% of pairs within 1.5 dB\n",
                  ds[ds.size() / 2], ds[ds.size() / 20], 100.0 * double(under) / double(ds.size()));
    }
    // Facts move the sound the right way.
    const ProfileDef small = voiceModel(row("t-s", "portable", "Testco", "S", "", "1980s", bAM | bFM, 2, ckIC, pwBattery));
    const ProfileDef big = voiceModel(row("t-s", "portable", "Testco", "S", "", "1980s", bAM | bFM, 6.5f, ckIC, pwBattery));
    check(big.p.spkFs < small.p.spkFs * 0.5f, "a bigger speaker does not go deeper");
    ModelRow tw = row("t-t", "home", "Testco", "T", "", "1978", bAM | bFM, 10, ckTransistor, pwMains);
    tw.stereo = 1;
    tw.tweeters = 1;
    const ProfileDef hf = voiceModel(tw);
    check(hf.p.spkHigh >= 11000 && hf.info.band == Band::FM && hf.info.stereo, "hi-fi receiver not wide-band FM stereo");
    const ProfileDef tube = voiceModel(row("t-u", "vintage", "Testco", "U", "", "1938", bAM, 8, ckTube, pwMains));
    check(tube.p.amp == Amp::Tube && tube.p.hum != Hum::None && tube.info.band == Band::AM, "tube set without tube sound");
    check(voiceModel(row("t-w", "weather", "Testco", "W", "", "2005", bWX | bAM | bFM, 2.5f, ckIC, pwBattery)).info.band ==
              Band::Weather, "weather radio not on the weather band");
    const ProfileDef ssb = voiceModel(row("t-h", "transceiver", "Testco", "H", "", "2010", bSSB | bAM | bFM, 3, ckDSP, pwMains));
    check(ssb.info.band == Band::SSB && ssb.p.agcHangMs > 0, "ham rig not on SSB with AGC hang");
    const ProfileDef hd = voiceModel(row("t-d", "digital", "Testco", "D", "", "2008", bHD | bAM | bFM, 3, ckIC, pwMains));
    check(hd.info.band == Band::HD && hd.p.codec == Codec::HD1, "HD radio without HD sound");
    ModelRow btr = row("t-b", "modern", "Testco", "B", "", "2018", bBT, 2, ckDSP, pwBattery);
    btr.stereo = 1;
    check(voiceModel(btr).p.codec == Codec::Bluetooth, "Bluetooth speaker without the Bluetooth codec");
    ModelRow ear = row("t-e", "transistor", "Testco", "E", "", "1962", bAM, 2, ckTransistor, pwBattery);
    ear.features = ftEarphone;
    check(voiceModel(ear).info.defaultRoom == Room::None, "earphone radio has a room");
    // No year in the research: no era in the menus, voiced as typical for the kind (a tube set here).
    const ProfileDef undated = voiceModel(row("t-n", "vintage", "Testco", "N", "", "", bAM, 6, ckTypical, pwTypical));
    check(undated.p.amp == Amp::Tube && undated.info.era.empty(), "an undated vintage set is not a tube set");
    // Researched audio watts set the headroom: a few hundred milliwatts clip sooner than a few watts.
    ModelRow lo = row("t-l", "portable", "Testco", "L", "", "1980s", bAM | bFM, 3, ckIC, pwBattery), hi = lo;
    lo.watts = 0.3f;
    hi.watts = 3.0f;
    check(voiceModel(lo).p.headroom < voiceModel(hi).p.headroom, "audio watts do not change the headroom");
    // `voice` words.
    ModelRow v = a;
    v.voice = "bass+4, hi*1.2, room=Kitchen, peak=900:3:1.2, hiss*0.5";
    std::string errs;
    const ProfileDef vd = voiceModel(v, &errs);
    check(errs.empty() && vd.info.defaultRoom == Room::Kitchen, "voice words not applied: " + errs);
    v.voice = "bogus+1";
    errs.clear();
    voiceModel(v, &errs);
    check(errs == "bogus+1", "an unknown voice word was not reported");
    // Every kind of radio, circuit, power and speaker size gives sane settings.
    const char* types[] = {"vintage", "transistor", "clock", "portable", "boombox", "weather", "car",
                           "home", "digital", "shortwave", "transceiver", "scanner", "modern"};
    const unsigned bandSets[] = {bAM, bAM | bFM, bFM, bAM | bFM | bSW, bWX | bAM | bFM, bHD | bAM | bFM, bDAB | bFM,
                                 bSat, bNet, bBT, bCB, bSSB | bAM, bNFM, bScan, bLW | bAM};
    int combos = 0, oddCombos = 0;
    for (const char* t : types)
      for (unsigned bs : bandSets)
        for (unsigned char ck = 0; ck < ckCount; ++ck)
          for (unsigned char pw = 0; pw < pwCount; ++pw)
            for (float spk : {0.0f, 1.0f, 3.0f, 6.5f, 12.0f}) {
              ModelRow r = row("t-x", t, "Testco", "X", "", "1985", bs, spk, ck, pw);
              r.stereo = (combos & 1) ? 1 : 0;
              const ProfileDef d = voiceModel(r);
              const ProfileParams& p = d.p;
              ++combos;
              bool ok = std::isfinite(p.spkFs) && std::isfinite(p.spkHigh) && p.spkFs >= 0 && p.spkFs <= 1200 &&
                        p.spkHigh >= 1500 && p.spkHigh <= 18000 && p.agc >= 0 && p.agc <= 0.95f && p.peakCount <= dsp::kMaxPeaks &&
                        (p.rxHigh == 0 || p.rxHigh > p.rxLow * 2) && p.spkHigh > p.spkFs * 3 && p.hiss >= 0 &&
                        p.hiss < 0.01f && p.drive > 0.3f && p.drive < 3.0f;
              for (int k = 0; k < p.peakCount; ++k)
                ok = ok && std::isfinite(p.peaks[k].hz) && p.peaks[k].hz > 20 && p.peaks[k].hz < 20000 &&
                     std::fabs(p.peaks[k].db) <= 12 && p.peaks[k].q > 0.2f;
              if (!ok && ++oddCombos <= 20) check(false, std::string("odd settings for ") + t + " " + std::to_string(bs));
            }
    std::printf("  %d combinations of kind, bands, circuit, power and speaker size voiced; %s\n", combos,
                oddCombos ? "some odd (above)" : "all sane");
  }

  // ---- 14. the self-test ----
  std::printf("\n14. The app's self-test: every radio for 1 s of audio, one after another (as core/selftest.cpp)\n");
  {
    const auto t0 = std::chrono::steady_clock::now();
    uint32_t seed = 1;
    std::vector<float> buf(512 * 2);
    double worstMs = 0;
    std::string worstId;
    for (const auto& p : profiles) {
      RadioDsp d(48000);
      DspSettings st;
      st.profileId = p.id;
      d.setSettings(st);
      const auto t1 = std::chrono::steady_clock::now();
      for (int block = 0; block < 48000 / 512; ++block) {
        for (int i = 0; i < 512; ++i) {
          seed = seed * 1664525u + 1013904223u;
          const float noise = ((seed >> 9) / 8388608.0f - 1.0f) * 0.1f;
          const float tone = 0.3f * std::sin(2 * 3.14159265f * 220.0f * float(block * 512 + i) / 48000.0f);
          buf[size_t(i) * 2] = tone + noise;
          buf[size_t(i) * 2 + 1] = tone - noise;
        }
        d.process(buf.data(), 512);
      }
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
      if (ms > worstMs) {
        worstMs = ms;
        worstId = p.id;
      }
    }
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  %zu radios in %.1f s on this Mac; slowest %s %.1f ms for 1 s of audio\n", profiles.size(), sec,
                worstId.c_str(), worstMs);
  }

  std::printf("\n%s (%d failure%s)\n", gFailures ? "SOME CHECKS FAILED" : "All checks passed", gFailures,
              gFailures == 1 ? "" : "s");
  return gFailures ? 1 : 0;
}
