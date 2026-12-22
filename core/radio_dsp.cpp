// Radio sound engine (see radio_dsp.h). Portable C++17, no platform headers.
//
// Per profile, one Chain runs:
//   digital codec (HD/DAB/satellite/Bluetooth/stream: STFT artifacts, dropouts; HD acquisition after
//      tuning and blend to analog FM, per-radio timing and time-alignment slips; HD2+ silence/mutes)
//   -> far-end transmitter processing (CB, ham, two-way)
//   -> reception (AM fading, static, crackle, whistles, ignition; shortwave selective fading and
//      carrier-fade distortion unless the radio has a synchronous detector; SSB product detection;
//      CB AM with noise limiter and squelch; FM hiss, stereo->mono blend, multipath; NBFM squelch
//      and picket-fencing; tuning sounds)
//   -> receiver bandwidth -> AGC (with hang) -> DSP noise reduction -> tone/bass knobs -> amplifier
//      (tube / class-B transistor / IC, battery sag and motorboating) + hum or vibrator buzz + amp hiss
//      -> speaker (resonant high-pass, roll-off, peaks, excursion) -> cabinet reflections -> stereo
//      width -> room (FDN reverb, slap, road rumble) -> loudness makeup.
// RadioDsp crossfades between two Chains when the radio changes, ramps knob changes, and ends with a
// peak limiter so the output never exceeds +-1. "original" and bypass leave the buffer untouched.
#include "radio_dsp.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "dsp_blocks.h"
#include "dsp_caltable.h"
#include "dsp_profiles.h"

namespace wd {

using namespace dsp;

namespace {

constexpr int kBlock = 256;  // internal block (frames)
constexpr int kCtl = 32;     // control-rate interval (frames)
constexpr float kAgcTarget = 0.3f;
constexpr float kKeepMinDb = -6.0f, kKeepMaxDb = 9.0f;  // range of the program-adaptive loudness keeper
constexpr float kRefLevel = 0.15f;  // K-weighted RMS the chain works at, whatever the stream's level

// Bump when a change to the engine changes how loud radios come out (anything from the input to the
// limiter): the precomputed calibration table (dsp_caltable.h) is then ignored until it is written again.
constexpr uint32_t kCalVersion = 3;  // 2: limiter release 120 -> 40 ms; 3: natural fading (Rician, carrier AGC)

// ------------------------------------------------------------------------------------------------
// Rooms

struct RoomSpec {
  float scale, rt60, dampHz, wet, preMs, slapMs, slapGain, rumble;
};

RoomSpec roomSpec(Room r) {
  switch (r) {
    case Room::Bedroom: return {0.55f, 0.32f, 4500, 0.10f, 3, 0, 0, 0};
    case Room::Kitchen: return {0.70f, 0.55f, 7500, 0.15f, 4, 0, 0, 0};
    case Room::LivingRoom: return {0.90f, 0.50f, 4200, 0.12f, 6, 0, 0, 0};
    case Room::Car: return {0.22f, 0.11f, 3500, 0.20f, 1, 0, 0, 0.006f};
    case Room::Garage: return {1.25f, 1.05f, 6000, 0.21f, 8, 0, 0, 0};
    case Room::Bathroom: return {0.50f, 0.85f, 8500, 0.27f, 2, 0, 0, 0};
    case Room::Outdoors: return {0, 0, 0, 0, 0, 95, 0.07f, 0};
    case Room::Hall: return {2.0f, 1.7f, 5000, 0.24f, 16, 0, 0, 0};
    default: return {0, 0, 0, 0, 0, 0, 0, 0};
  }
}

// Four-line feedback delay network with Hadamard mixing and damping.
struct Fdn {
  DelayLine line[4];
  DelayLine pre;
  int len[4] = {8, 8, 8, 8};
  float g[4] = {0, 0, 0, 0};
  OnePole damp[4];
  int preLen = 1;
  float wet = 0;
  bool on = false;

  void init(double fs) {
    const int maxLen = int(2.05 * 0.0475 * fs) + 8;
    for (auto& l : line) l.init(maxLen);
    pre.init(int(0.03 * fs) + 8);
  }
  void configure(double fs, const RoomSpec& s) {
    on = s.wet > 0 && s.rt60 > 0;
    wet = s.wet;
    static const double base[4] = {0.0313, 0.0379, 0.0417, 0.0473};
    for (int i = 0; i < 4; ++i) {
      len[i] = std::max(8, std::min(line[i].size - 2, int(base[i] * std::max(0.05f, s.scale) * fs)));
      g[i] = on ? float(std::pow(10.0, -3.0 * (double(len[i]) / fs) / s.rt60)) : 0.0f;
      damp[i].setHz(fs, s.dampHz > 0 ? s.dampHz : 5000);
    }
    preLen = std::max(1, std::min(pre.size - 2, int(s.preMs * 0.001 * fs)));
    clear();
  }
  void clear() {
    for (auto& l : line) l.clear();
    pre.clear();
    for (auto& d : damp) d.y = 0;
  }
  inline void process(float x, float& oL, float& oR) {
    pre.write(x);
    const float xin = pre.read(preLen);
    float o[4];
    for (int i = 0; i < 4; ++i) o[i] = damp[i].process(line[i].read(len[i]));
    const float h0 = 0.5f * (o[0] + o[1] + o[2] + o[3]);
    const float h1 = 0.5f * (o[0] - o[1] + o[2] - o[3]);
    const float h2 = 0.5f * (o[0] + o[1] - o[2] - o[3]);
    const float h3 = 0.5f * (o[0] - o[1] - o[2] + o[3]);
    line[0].write(0.5f * xin + g[0] * h0);
    line[1].write(-0.5f * xin + g[1] * h1);
    line[2].write(0.5f * xin + g[2] * h2);
    line[3].write(-0.5f * xin + g[3] * h3);
    oL = (o[0] + 0.6f * o[2] - 0.3f * o[3]) * wet;
    oR = (o[1] + 0.6f * o[3] - 0.3f * o[2]) * wet;
  }
};

// ------------------------------------------------------------------------------------------------
// Mains hum, power-supply buzz, vibrator buzz: one cycle wavetable.

struct HumOsc {
  float table[1024];
  float phase = 0, inc = 0;
  bool on = false;
  bool edge = false;  // the last next() crossed a half cycle (vibrator contacts switching)

  void build(Hum kind, int mainsHz, double fs) {
    on = kind != Hum::None;
    phase = 0;
    if (!on) return;
    static const float tube[] = {0.5f, 1.0f, 0.2f, 0.3f, 0.05f, 0.1f};
    static const float acdc[] = {1.0f, 0.5f, 0.35f, 0.2f, 0.15f, 0.1f, 0.08f, 0.05f};
    static const float xfmr[] = {1.0f, 0.6f, 0.45f, 0.3f, 0.25f, 0.2f, 0.15f, 0.1f};
    static const float vib[] = {1.0f, 0.2f, 0.33f, 0.1f, 0.2f, 0.05f, 0.14f, 0.03f, 0.11f};
    static const float motor[] = {1.0f, 0.7f, 0.1f};
    const float* amps = tube;
    int count = 6;
    float f0 = float(mainsHz);
    switch (kind) {
      case Hum::TubeFullWave: amps = tube; count = 6; break;
      case Hum::ACDC: amps = acdc; count = 8; break;
      case Hum::Transformer: amps = xfmr; count = 8; f0 = 2.0f * float(mainsHz); break;
      case Hum::Vibrator: amps = vib; count = 9; f0 = 115.0f; break;
      case Hum::ClockMotor: amps = motor; count = 3; break;
      case Hum::None: break;
    }
    float mx = 1e-6f;
    for (int i = 0; i < 1024; ++i) {
      double v = 0;
      for (int h = 0; h < count; ++h) {
        if (f0 * float(h + 1) > fs * 0.45) break;
        v += amps[h] * std::sin(2.0 * kPi * (h + 1) * i / 1024.0 + 0.7 * h);
      }
      table[i] = float(v);
      mx = std::max(mx, std::fabs(table[i]));
    }
    for (float& t : table) t /= mx;
    inc = float(f0 * 1024.0 / fs);
  }
  inline float next() {
    const int i = int(phase);
    const float fr = phase - float(i);
    const float a = table[i & 1023], b = table[(i + 1) & 1023];
    const bool firstHalf = phase < 512.0f;
    phase += inc;
    if (phase >= 1024.0f) phase -= 1024.0f;
    edge = firstHalf != (phase < 512.0f);
    return a + (b - a) * fr;
  }
};

// ------------------------------------------------------------------------------------------------
// Low-bitrate codec character: sqrt-Hann STFT (50% overlap), band-limit, bin dropout, magnitude
// quantization, noise-substituted high band ("SBR" swirl), parametric-stereo narrowing, and
// corrupted frames (DAB "bubbling"). Latency = N samples.

class StftCodec {
 public:
  void init(double fs) {
    fs_ = fs;
    n_ = 256;
    while (n_ < int(fs * 0.0107) && n_ < 2048) n_ *= 2;
    hop_ = n_ / 2;
    fft_.init(n_);
    win_.resize(size_t(n_));
    for (int k = 0; k < n_; ++k) win_[size_t(k)] = float(std::sin(kPi * k / n_));
    for (int c = 0; c < 2; ++c) {
      in_[c].assign(size_t(n_), 0.0f);
      acc_[c].assign(size_t(n_), 0.0f);
      sr_[c].assign(size_t(n_ / 2 + 1), 0.0f);
      si_[c].assign(size_t(n_ / 2 + 1), 0.0f);
      prevMag_[c].assign(size_t(n_ / 2 + 1), 0.0f);
    }
    mag_.assign(size_t(n_ / 2 + 1), 0.0f);
    re_.assign(size_t(n_), 0.0f);
    im_.assign(size_t(n_), 0.0f);
    Rng r(777);
    for (int i = 0; i < kPhases; ++i) {
      const float a = r.uni() * kTwoPiF;
      phC_[i] = std::cos(a);
      phS_[i] = std::sin(a);
    }
    reset();
  }
  int latency() const { return n_; }

  void configure(Codec kind, float q, bool stereo) {
    stereo_ = stereo;
    q = clampf(q, 0.0f, 1.0f);
    const float binHz = float(fs_ / n_);
    const int K = n_ / 2;
    auto bin = [&](float hz) { return std::max(1, std::min(K, int(hz / binHz + 0.5f))); };
    float cut = 15000, sbr = 15000, drop = 4000;
    dropThr_ = 0;
    qLevels_ = 0;
    keep_ = 1;
    envA_ = 0.6f;
    ps_ = false;
    switch (kind) {
      case Codec::None: break;
      case Codec::HD1:
        cut = 14500 + 1000 * q;
        sbr = cut;
        drop = 5000;
        dropThr_ = 0.02f + 0.04f * (1 - q);
        break;
      case Codec::HDSub:
        cut = 9000 + 4000 * q;
        sbr = 0.62f * cut;
        drop = 2000;
        dropThr_ = 0.07f + 0.15f * (1 - q);
        qLevels_ = 6;
        keep_ = 0.25f;
        envA_ = 0.7f;
        break;
      case Codec::DABPlus:
        cut = 13500 + 1500 * q;
        sbr = 8000 + 1500 * q;
        drop = 2500;
        dropThr_ = 0.05f + 0.12f * (1 - q);
        qLevels_ = 8;
        keep_ = 0.3f;
        envA_ = 0.6f;
        ps_ = true;
        break;
      case Codec::DABMP2:
        cut = 13000 + 2000 * q;
        sbr = cut;
        drop = 3000;
        dropThr_ = 0.04f + 0.1f * (1 - q);
        qLevels_ = 5;
        break;
      case Codec::Satellite:
        cut = 11000 + 3000 * q;
        sbr = 0.7f * cut;
        drop = 2500;
        dropThr_ = 0.06f + 0.12f * (1 - q);
        qLevels_ = 7;
        keep_ = 0.35f;
        envA_ = 0.65f;
        break;
      case Codec::Bluetooth:
        cut = 14000 + 2000 * q;
        sbr = cut;
        drop = 7000;
        dropThr_ = 0.03f + 0.1f * (1 - q);
        qLevels_ = 10;
        break;
      case Codec::Stream:  // internet stream: on a weak network the bitrate (and quality) drops
        if (q >= 0.999f) {  // full quality: untouched
          cutBin_ = sbrBin_ = dropBin_ = psBin_ = K + 1;
          return;
        }
        cut = 7000 + 9000 * q;
        sbr = cut;
        drop = 3000;
        dropThr_ = 0.12f * (1 - q);
        qLevels_ = q < 0.5f ? 6 : 0;
        break;
    }
    cutBin_ = bin(std::min(cut, float(fs_) * 0.48f));
    sbrBin_ = std::min(cutBin_, bin(sbr));
    dropBin_ = std::min(sbrBin_, bin(drop));
    psBin_ = bin(1500);
  }

  void reset() {
    for (int c = 0; c < 2; ++c) {
      std::fill(in_[c].begin(), in_[c].end(), 0.0f);
      std::fill(acc_[c].begin(), acc_[c].end(), 0.0f);
      std::fill(prevMag_[c].begin(), prevMag_[c].end(), 0.0f);
      for (float& e : env_[c]) e = 0;
    }
    pos_ = 0;
    corruptMode_ = 0;
    corruptHold_ = 0;
  }
  void setCorrupt(bool c) { corrupt_ = c; }

  inline void process(float& l, float& r) {
    const size_t w = size_t(n_ - hop_ + pos_);
    in_[0][w] = l;
    in_[1][w] = r;
    l = acc_[0][size_t(pos_)];
    r = acc_[1][size_t(pos_)];
    if (++pos_ >= hop_) {
      frame();
      pos_ = 0;
    }
  }

 private:
  static constexpr int kPhases = 1024;
  static constexpr int kBands = 6;

  void frame() {
    const int N = n_, K = n_ / 2;
    float* re = re_.data();
    float* im = im_.data();
    for (int k = 0; k < N; ++k) {
      re[k] = in_[0][size_t(k)] * win_[size_t(k)];
      im[k] = stereo_ ? in_[1][size_t(k)] * win_[size_t(k)] : 0.0f;
    }
    fft_.transform(re, im, false);
    // Split the packed transform into the two real spectra.
    for (int k = 0; k <= K; ++k) {
      const int kk = (N - k) & (N - 1);
      sr_[0][size_t(k)] = 0.5f * (re[k] + re[kk]);
      si_[0][size_t(k)] = 0.5f * (im[k] - im[kk]);
      sr_[1][size_t(k)] = 0.5f * (im[k] + im[kk]);
      si_[1][size_t(k)] = -0.5f * (re[k] - re[kk]);
    }
    // Corruption mode is held for a few frames so bubbling has a gurgle rate, not a buzz.
    if (corrupt_) {
      if (--corruptHold_ <= 0) {
        const float u = rng_.uni();
        corruptMode_ = u < 0.18f ? 1 : (u < 0.42f ? 2 : 3);
        corruptHold_ = 2 + int(rng_.uni() * 6.0f);
      }
    } else {
      corruptMode_ = 0;
    }
    processSpectrum(0);
    if (stereo_) processSpectrum(1);
    if (ps_ && stereo_) {  // parametric stereo: narrow, slightly phasey image above 1.5 kHz
      for (int k = psBin_; k <= K; ++k) {
        const float mr = 0.5f * (sr_[0][size_t(k)] + sr_[1][size_t(k)]);
        const float mi = 0.5f * (si_[0][size_t(k)] + si_[1][size_t(k)]);
        const float dr = 0.5f * (sr_[0][size_t(k)] - sr_[1][size_t(k)]) * 0.45f;
        const float di = 0.5f * (si_[0][size_t(k)] - si_[1][size_t(k)]) * 0.45f;
        sr_[0][size_t(k)] = mr + dr;
        si_[0][size_t(k)] = mi + di;
        sr_[1][size_t(k)] = mr - dr;
        si_[1][size_t(k)] = mi - di;
      }
    }
    si_[0][0] = si_[1][0] = 0.0f;
    si_[0][size_t(K)] = si_[1][size_t(K)] = 0.0f;
    // Recombine: Z[k] = L[k] + i R[k]; Z[N-k] = conj(L[k]) + i conj(R[k]).
    for (int k = 0; k <= K; ++k) {
      const float lr = sr_[0][size_t(k)], li = si_[0][size_t(k)];
      const float rr = stereo_ ? sr_[1][size_t(k)] : 0.0f, ri = stereo_ ? si_[1][size_t(k)] : 0.0f;
      re[k] = lr - ri;
      im[k] = li + rr;
      if (k > 0 && k < K) {
        re[N - k] = lr + ri;
        im[N - k] = -li + rr;
      }
    }
    fft_.transform(re, im, true);
    for (int c = 0; c < 2; ++c) {
      float* acc = acc_[c].data();
      std::memmove(acc, acc + hop_, sizeof(float) * size_t(N - hop_));
      std::fill(acc + (N - hop_), acc + N, 0.0f);
      const float* src = c == 0 ? re : im;
      for (int k = 0; k < N; ++k) acc[k] += src[k] * win_[size_t(k)];
      float* in = in_[c].data();
      std::memmove(in, in + hop_, sizeof(float) * size_t(N - hop_));
    }
  }

  void processSpectrum(int c) {
    const int K = n_ / 2;
    float* R = sr_[c].data();
    float* I = si_[c].data();
    float* prev = prevMag_[c].data();
    for (int k = cutBin_; k <= K; ++k) R[k] = I[k] = 0.0f;
    if (cutBin_ <= K && cutBin_ - 1 > 0) {
      R[cutBin_ - 1] *= 0.5f;
      I[cutBin_ - 1] *= 0.5f;
    }
    if (corruptMode_ == 1) {  // muted frame
      for (int k = 0; k <= K; ++k) R[k] = I[k] = 0.0f;
    } else if (corruptMode_ == 2) {  // repeated old spectrum with new phases (stutter / gurgle)
      for (int k = 1; k < cutBin_; ++k) {
        const int p = int(rng_.next() & (kPhases - 1));
        R[k] = prev[k] * phC_[p];
        I[k] = prev[k] * phS_[p];
      }
    } else if (corruptMode_ == 3) {  // scrambled groups
      for (int g0 = 1; g0 < cutBin_; g0 += 8) {
        const float gain = rng_.uni() < 0.3f ? 0.0f : rng_.range(0.3f, 1.8f);
        for (int k = g0; k < std::min(g0 + 8, cutBin_); ++k) {
          const int p = int(rng_.next() & (kPhases - 1));
          const float r = R[k], i = I[k];
          R[k] = (r * phC_[p] - i * phS_[p]) * gain;
          I[k] = (r * phS_[p] + i * phC_[p]) * gain;
        }
      }
    }
    // Low-magnitude bin dropout and coarse magnitude quantization ("watery" artifacts).
    if (dropThr_ > 0 && dropBin_ < sbrBin_) {
      for (int k = dropBin_; k < sbrBin_; ++k) mag_[size_t(k)] = std::sqrt(R[k] * R[k] + I[k] * I[k]);
      for (int g0 = dropBin_; g0 < sbrBin_; g0 += 16) {
        const int g1 = std::min(g0 + 16, sbrBin_);
        float mx = 0;
        for (int k = g0; k < g1; ++k) mx = std::max(mx, mag_[size_t(k)]);
        if (mx <= 1e-9f) continue;
        const float thr = dropThr_ * mx;
        const float step = qLevels_ > 0 ? mx / float(qLevels_) : 0.0f;
        for (int k = g0; k < g1; ++k) {
          const float m = mag_[size_t(k)];
          if (m < thr * (0.6f + 0.8f * rng_.uni())) {
            R[k] = I[k] = 0.0f;
            continue;
          }
          if (step > 0 && m > 0) {
            const float mq = std::floor(m / step + 0.5f) * step;
            const float s = mq / m;
            R[k] *= s;
            I[k] *= s;
          }
        }
      }
    }
    // High band rebuilt from smoothed band energy with fresh phases (spectral band replication swirl).
    if (sbrBin_ < cutBin_) {
      const int width = std::max(1, (cutBin_ - sbrBin_ + kBands - 1) / kBands);
      int b = 0;
      for (int g0 = sbrBin_; g0 < cutBin_ && b < kBands; g0 += width, ++b) {
        const int g1 = std::min(g0 + width, cutBin_);
        float e = 0;
        for (int k = g0; k < g1; ++k) e += R[k] * R[k] + I[k] * I[k];
        env_[c][b] = env_[c][b] * envA_ + e * (1.0f - envA_);
        const float target = std::sqrt(env_[c][b] / float(g1 - g0));
        for (int k = g0; k < g1; ++k) {
          const int p = int(rng_.next() & (kPhases - 1));
          const float m = target * rng_.range(0.6f, 1.4f) * (1.0f - keep_);
          R[k] = R[k] * keep_ + phC_[p] * m;
          I[k] = I[k] * keep_ + phS_[p] * m;
        }
      }
    }
    for (int k = 0; k <= K; ++k) prev[k] = corruptMode_ == 0 ? std::sqrt(R[k] * R[k] + I[k] * I[k]) : prev[k];
  }

  double fs_ = 48000;
  int n_ = 512, hop_ = 256, pos_ = 0;
  Fft fft_;
  std::vector<float> win_, in_[2], acc_[2], sr_[2], si_[2], prevMag_[2], mag_, re_, im_;
  float phC_[kPhases], phS_[kPhases];
  float env_[2][kBands] = {};
  bool stereo_ = false, ps_ = false, corrupt_ = false;
  int corruptMode_ = 0, corruptHold_ = 0;
  int cutBin_ = 1, sbrBin_ = 1, dropBin_ = 1, psBin_ = 1;
  float dropThr_ = 0, keep_ = 1, envA_ = 0.6f;
  int qLevels_ = 0;
  Rng rng_{4242};
};

// ------------------------------------------------------------------------------------------------
// DSP noise reduction of modern transceivers: spectral subtraction (sqrt-Hann STFT, 50% overlap) with
// fast gain smoothing, so hiss drops away and what is left sounds slightly watery, the way DSP NR
// does. Mono. Latency = N samples.
// The noise to subtract is the radio's own hiss as it reaches this point: its level (setNoiseVar,
// every sample: the static's variance times the AGC gain squared) through the receiver filters
// (setShape). A real NR has to estimate that from the signal; knowing it means held notes and
// steady music are never mistaken for noise, while crackles and static crashes still get through.

class SpectralNr {
 public:
  void init(double fs) {
    fs_ = fs;
    n_ = 256;
    while (n_ < int(fs * 0.0107) && n_ < 2048) n_ *= 2;
    hop_ = n_ / 2;
    fft_.init(n_);
    win_.resize(size_t(n_));
    for (int k = 0; k < n_; ++k) win_[size_t(k)] = float(std::sin(kPi * k / n_));
    in_.assign(size_t(n_), 0.0f);
    acc_.assign(size_t(n_), 0.0f);
    re_.assign(size_t(n_), 0.0f);
    im_.assign(size_t(n_), 0.0f);
    shape_.assign(size_t(n_ / 2 + 1), float(n_) * 0.5f);
    gain_.assign(size_t(n_ / 2 + 1), 1.0f);
    reset();
  }
  void setAmount(float a) {
    a = clampf(a, 0.0f, 1.0f);
    over_ = 1.0f + 2.0f * a;
    floor_ = dbToGain(-4.0f - 14.0f * a);
  }
  // Power per bin of unit-variance white noise after the given filters: |H|^2 times the window's
  // energy (N/2 for sqrt-Hann).
  void setShape(const Biquad* filters, int count) {
    const int K = n_ / 2;
    for (int k = 0; k <= K; ++k) {
      const double w = 2.0 * kPi * double(k) / double(n_);
      double h2 = 1.0;
      for (int j = 0; j < count; ++j) h2 *= filters[j].magSq(w);
      shape_[size_t(k)] = float(h2 * 0.5 * double(n_));
    }
  }
  inline void setNoiseVar(float v) { var_ = v; }
  void reset() {
    std::fill(in_.begin(), in_.end(), 0.0f);
    std::fill(acc_.begin(), acc_.end(), 0.0f);
    std::fill(gain_.begin(), gain_.end(), 1.0f);
    pos_ = 0;
  }
  inline float process(float x) {
    in_[size_t(n_ - hop_ + pos_)] = x;
    const float y = acc_[size_t(pos_)];
    if (++pos_ >= hop_) {
      frame();
      pos_ = 0;
    }
    return y;
  }

 private:
  void frame() {
    const int N = n_, K = n_ / 2;
    float* re = re_.data();
    float* im = im_.data();
    for (int k = 0; k < N; ++k) {
      re[k] = in_[size_t(k)] * win_[size_t(k)];
      im[k] = 0.0f;
    }
    fft_.transform(re, im, false);
    for (int k = 0; k <= K; ++k) {
      const float p = re[k] * re[k] + im[k] * im[k] + 1e-14f;
      const float nz = var_ * shape_[size_t(k)];
      const float g = std::max(floor_, 1.0f - over_ * nz / p);
      float& gs = gain_[size_t(k)];
      gs += 0.5f * (g - gs);
      re[k] *= gs;
      im[k] *= gs;
      if (k > 0 && k < K) {
        re[N - k] *= gs;
        im[N - k] *= gs;
      }
    }
    fft_.transform(re, im, true);
    float* acc = acc_.data();
    std::memmove(acc, acc + hop_, sizeof(float) * size_t(N - hop_));
    std::fill(acc + (N - hop_), acc + N, 0.0f);
    for (int k = 0; k < N; ++k) acc[k] += re[k] * win_[size_t(k)];
    float* in = in_.data();
    std::memmove(in, in + hop_, sizeof(float) * size_t(N - hop_));
  }

  double fs_ = 48000;
  int n_ = 512, hop_ = 256, pos_ = 0;
  Fft fft_;
  std::vector<float> win_, in_, acc_, re_, im_, shape_, gain_;
  float over_ = 1.0f, floor_ = 0.5f, var_ = 0.0f;
};

// ------------------------------------------------------------------------------------------------
// Final peak limiter: instant attack at 0.95, ~40 ms release. Output never exceeds +-1. A radio that needs
// makeup gain (a narrow one) goes over on a loud station's peaks; a quick release costs it little loudness
// (120 ms cost up to 2 dB on loud speech).

struct Limiter {
  float gain = 1.0f, rel = 0.0f;
  void init(double fs) { rel = float(1.0 - std::exp(-1.0 / (0.04 * fs))); }
  void reset() { gain = 1.0f; }
  inline void process(float& l, float& r) {
    const float pk = std::max(std::fabs(l), std::fabs(r));
    if (pk * gain > 0.95f)
      gain = 0.95f / pk;
    else
      gain += (1.0f - gain) * rel;
    l = clampf(l * gain, -1.0f, 1.0f);
    r = clampf(r * gain, -1.0f, 1.0f);
  }
};

float batteryVolts(int battery) { return battery >= 2 ? 0.55f : (battery == 1 ? 0.78f : 1.0f); }

Adjustments sanitize(const Adjustments& a) {
  Adjustments s = a;
  auto fix = [](float v, float lo, float hi, float def) { return std::isfinite(v) ? clampf(v, lo, hi) : def; };
  s.reception = fix(a.reception, 0.0f, 1.0f, 0.85f);
  s.tone = fix(a.tone, -1.0f, 1.0f, 0.0f);
  s.bass = fix(a.bass, -1.0f, 1.0f, 0.0f);
  s.noise = fix(a.noise, -1.0f, 1.0f, 0.0f);
  s.drive = fix(a.drive, -1.0f, 1.0f, 0.0f);
  if (s.room < -1 || s.room >= int(Room::Count)) s.room = -1;
  s.battery = std::max(0, std::min(2, a.battery));
  return s;
}

// ------------------------------------------------------------------------------------------------
// One radio.

// A radio's fixed filters (receiver bandwidth, speaker, its peaks), as the chain sets them up.
struct FixedFilters {
  Biquad rxHp, rxLp[4], spkHp1, spkHp2, spkLp, pk[kMaxPeaks];
  int rxLpN = 0;
};

void designFixedFilters(const ProfileParams& P, double fs, FixedFilters& F) {
  if (P.rxLow > 0)
    F.rxHp.highpass(fs, P.rxLow, 0.707);
  else
    F.rxHp.off();
  F.rxLpN = 0;
  if (P.rxHigh > 0 && P.rxHigh < fs * 0.45) {
    double qs[4];
    F.rxLpN = butterworthQs(P.rxOrder, qs);
    for (int k = 0; k < F.rxLpN; ++k) F.rxLp[k].lowpass(fs, P.rxHigh, qs[k]);
  }
  if (P.spkFs > 0)
    F.spkHp1.highpass(fs, P.spkFs, P.spkQ);
  else
    F.spkHp1.off();
  if (P.spkFs > 0 && P.spkOrder >= 4)
    F.spkHp2.highpass(fs, P.spkFs * 0.85, 0.6);
  else
    F.spkHp2.off();
  if (P.spkHigh > 0 && P.spkHigh < fs * 0.45)
    F.spkLp.lowpass(fs, P.spkHigh, P.spkHighQ);
  else
    F.spkLp.off();
  for (int k = 0; k < P.peakCount && k < kMaxPeaks; ++k) F.pk[k].peak(fs, P.peaks[k].hz, P.peaks[k].q, P.peaks[k].db);
}

// Cabinet reflections: delay (samples) for the box delay line, which holds 8 ms.
int boxDelaySamples(const ProfileParams& P, double fs) {
  return P.boxMs > 0 ? std::max(1, std::min(int(0.008 * fs) + 4, int(P.boxMs * 0.001 * fs))) : 0;
}

class Chain {
 public:
  void init(double fs, uint32_t seed) {
    fs_ = fs;
    dt_ = float(1.0 / fs);
    rng_ = Rng(seed);
    rngN_[0] = Rng(seed * 2654435761u + 1u);
    rngN_[1] = Rng(seed * 2246822519u + 7u);
    rngT_ = Rng(seed ^ 0xA5A5A5A5u);
    codec_.init(fs);
    nr_.init(fs);
    sel_.init(int(0.006 * fs) + 4);
    for (auto& b : box_) b.init(int(0.008 * fs) + 4);
    for (auto& a : ana_) a.init(codec_.latency() + int(0.3 * fs) + 8);
    fdn_.init(fs);
    slap_.init(int(0.15 * fs) + 8);
    auto k = [&](double seconds) { return float(1.0 - std::exp(-1.0 / (seconds * fs))); };
    kS_ = k(0.005);
    kFast_ = k(0.015);
    kAgcS_ = k(0.002);
    const double ctlDt = double(kCtl) / fs;
    kKnob_ = float(1.0 - std::exp(-ctlDt / 0.06));
    kTune_ = float(1.0 - std::exp(-ctlDt / 0.08));
    kKeepUp_ = float(1.0 - std::exp(-ctlDt / 1.5));
    kKeepDown_ = float(1.0 - std::exp(-ctlDt / 0.6));
    kKeepWarm_ = float(1.0 - std::exp(-ctlDt / 0.15));
    kPause_ = float(1.0 - std::exp(-ctlDt / 0.06));
    aMs_ = 1.0 - std::exp(-ctlDt / 2.5);
    kLevel_ = float(1.0 - std::exp(-ctlDt / 1.0));
    warmTicks_ = std::max(1, int(fs / kCtl));
    sagA_ = k(0.005);
    sagR_ = k(0.08);
    mbInc_ = float(2.0 * kPi * 4.5 / fs);
    rumbleA_ = float(1.0 - std::exp(-2.0 * kPi * 70.0 / fs));
    slapLpA_ = float(1.0 - std::exp(-2.0 * kPi * 3000.0 / fs));
    boxLpA_ = float(1.0 - std::exp(-2.0 * kPi * 5000.0 / fs));
    vibDecay_ = float(std::exp(-1.0 / (0.0005 * fs)));
    configure(0, Adjustments(), 60, CalValue(), 0);
  }

  // HD radios on a sub-channel (HD2..HD8) have no analog program to fall back to.
  static bool hdSubFor(int idx, int hdChannel) {
    const auto& defs = profileDefs();
    if (idx < 0 || idx >= int(defs.size()) || defs[size_t(idx)].info.band != Band::HD) return false;
    return defs[size_t(idx)].p.codec == Codec::HDSub || (hdChannel >= 2 && hdChannel <= 8);
  }
  bool hdSub() const { return hdSub_; }
  bool hdLocking() const { return band_ == Band::HD && !hdLocked_; }

  // Calibration measures the radio as it sounds once locked: no HD acquisition after a reset.
  void setInstantLock(bool on) { instantLock_ = on; }

  // Not realtime-heavy: designs filters and clears state (used on profile switches). An HD radio
  // starts locked to the digital signal unless `acquire` (a new station): then it acquires first.
  void configure(int idx, const Adjustments& adjIn, int mainsHz, const CalValue& cal, int hdChannel,
                 bool acquire = false) {
    const auto& defs = profileDefs();
    if (idx < 0 || idx >= int(defs.size())) idx = 0;
    idx_ = idx;
    const ProfileDef& d = defs[size_t(idx)];
    P_ = d.p;
    info_ = &d.info;
    warm_ = 0;
    band_ = d.info.band;
    nch_ = d.info.stereo ? 2 : 1;
    battery_ = d.info.batteryPowered;
    hdSub_ = hdSubFor(idx, hdChannel);
    hdBlendOn_ = P_.hdBlend && !hdSub_;
    makeup_ = cal.makeup * P_.outTrim;
    sRef_ = cal.sRef;
    alpha_ = cal.alpha;
    mains_ = mainsHz;
    const Adjustments adj = sanitize(adjIn);
    adjT_ = adj;
    rec_ = adj.reception;
    tone_ = adj.tone;
    bass_ = adj.bass;
    noise_ = adj.noise;
    drive_ = adj.drive;
    battV_ = battery_ ? batteryVolts(adj.battery) : 1.0f;
    room_ = roomTarget_ = effectiveRoom(adj);
    roomGain_ = 1.0f;
    roomPhase_ = 0;
    if (P_.passthrough) return;
    designStatic();
    designKnobFilters();
    configureRoom();
    clearState(acquire);
    ctl_ = 0;
    controlTick(0.0f);
    snapSmoothers();
  }

  void setKnobs(const Adjustments& adjIn) {
    if (P_.passthrough) return;
    adjT_ = sanitize(adjIn);
    roomTarget_ = effectiveRoom(adjT_);
  }

  // New station: clears filter and delay state; an HD radio acquires the digital signal again.
  void reset() {
    if (P_.passthrough) return;
    clearState(true);
    snapSmoothers();
  }

  bool passthrough() const { return P_.passthrough; }
  // Samples until the chain's output starts after a configure or reset: a digital codec's latency.
  // Its sound then starts at full level, so RadioDsp waits for it before fading it in.
  int warming() const { return warm_; }
  int profile() const { return idx_; }
  float meter() const { return meter_; }

  // Calibration: with the keeper off, the chain sums the program's K-weighted energy before and after
  // its fixed filters instead; filterLoss() reports the totals as the keeper's loss measure in dB.
  void setKeeper(bool on) {
    keeperOn_ = on;
    totIn_ = totRx_ = totAll_ = totSc_ = 0.0;
  }
  float filterLoss() const { return lossDb(totIn_, totRx_, totAll_, totSc_); }
  float keeperDb() const { return keeperDb_; }

  void process(const float* inL, const float* inR, float* outL, float* outR, int n, float tuningTarget) {
    if (P_.passthrough) {
      std::memcpy(outL, inL, sizeof(float) * size_t(n));
      std::memcpy(outR, inR, sizeof(float) * size_t(n));
      return;
    }
    warm_ = std::max(0, warm_ - n);
    for (int i = 0; i < n; ++i) {
      if (ctl_ == 0) controlTick(tuningTarget);
      if (++ctl_ >= kCtl) ctl_ = 0;

      const float dith = (rng_.uni() - 0.5f) * 1e-9f;
      {  // loudness keeper analysis: the K-weighted program through this radio's fixed filters
        const float k = shK_.process(0.5f * (inL[i] + inR[i]) + dith);
        float r = k;
        if (shRxHp_.active) r = shRxHp_.process(r);
        for (int j = 0; j < rxLpN_; ++j) r = shRxLp_[j].process(r);
        float s = r;
        if (shSpkHp1_.active) s = shSpkHp1_.process(s);
        if (shSpkHp2_.active) s = shSpkHp2_.process(s);
        if (shSpkLp_.active) s = shSpkLp_.process(s);
        for (int j = 0; j < P_.peakCount; ++j) s = shPk_[j].process(s);
        const float sc = shSc_.active ? shSc_.process(r) : r;
        accIn_ += double(k) * k;
        accRx_ += double(r) * r;
        accAll_ += double(s) * s;
        accSc_ += double(sc) * sc;
      }
      float x0, x1 = 0.0f;
      if (nch_ == 1) {
        x0 = 0.5f * (inL[i] + inR[i]) * inGain_ + dith;
      } else {
        x0 = inL[i] * inGain_ + dith;
        x1 = inR[i] * inGain_ - dith;
      }

      // ---- digital transmission ----
      if (codecOn_) {
        const float raw0 = x0, raw1 = x1;
        codec_.process(x0, x1);
        if (hdBlendOn_) {
          ana_[0].write(raw0);
          if (nch_ == 2) ana_[1].write(raw1);
          float a0 = ana_[0].read(anaDelay_);
          float a1 = nch_ == 2 ? ana_[1].read(anaDelay_) : 0.0f;
          anaWidth_ += (anaWidthT_ - anaWidth_) * kS_;
          if (nch_ == 2) {
            const float m = 0.5f * (a0 + a1), s = 0.5f * (a0 - a1) * anaWidth_;
            a0 = m + s;
            a1 = m - s;
          }
          if (P_.multipath && mpOn_) {
            const float g = multipathGain();
            a0 *= g;
            a1 *= g;
          }
          a0 += anaHissLvl_ * fmHiss(0);
          if (nch_ == 2) a1 += anaHissLvl_ * fmHiss(1);
          blendAna_ += (blendAnaT_ - blendAna_) * (blendAnaT_ > blendAna_ ? kBlendOut_ : kBlendIn_);
          x0 += (a0 - x0) * blendAna_;
          x1 += (a1 - x1) * blendAna_;
        } else {
          digG_ += (digT_ - digG_) * kFast_;
          x0 *= digG_;
          x1 *= digG_;
        }
      }

      // ---- far-end transmitter: speech processor, "power mic", deviation limiter ----
      if (txK_ > 1.0f) {
        const float inv = 1.0f / txK_;
        x0 = fastTanh(x0 * txK_) * inv;
        if (nch_ == 2) x1 = fastTanh(x1 * txK_) * inv;
      }

      // ---- reception ----
      switch (band_) {
        case Band::AM:
        case Band::Longwave:
        case Band::Shortwave:
        case Band::CB:
        case Band::SSB: {
          fadeG_ += (fadeT_ - fadeG_) * kS_;
          rfG_ += (rfAgcG_ - rfG_) * kS_;
          float s = x0 * fadeG_ * rfG_;
          if (band_ == Band::Shortwave) {  // selective fading: a slowly moving comb
            sel_.write(s);
            selTau_ += (selTauT_ - selTau_) * kS_;
            s = (s + selDepth_ * sel_.readFrac(selTau_)) * selNorm_;
          }
          if (band_ != Band::SSB && !P_.syncDetector) {  // envelope detector (SSB and sync: clean)
            if (band_ == Band::Shortwave) {  // the carrier fades on its own and the envelope folds over
              carG_ += (carT_ - carG_) * kS_;
              s = std::fabs(carG_ + s) - carG_;
            }
            if (s < -0.7f) s = -0.7f + (s + 0.7f) * 0.3f;  // detector / negative-peak character
          }
          float nz = staticLvl_ * rngN_[0].white();
          if (rngN_[1].uni() < crackP_) startCrackle(crackScale_, 0.0005f, 0.004f);
          if (crashP_ > 0 && rngN_[1].uni() < crashP_) startCrackle(crashScale_, 0.02f, 0.08f);
          if (crEnv_ > 1e-6f) {
            nz += crEnv_ * rngN_[1].bi();
            crEnv_ *= crDecay_;
          }
          if (whLvl_ > 1e-7f) {
            nz += whLvl_ * sinStep(whPh_[0], whInc_[0]);
            if (band_ == Band::Shortwave) nz += whLvl_ * 0.7f * sinStep(whPh_[1], whInc_[1]);
          }
          if (P_.ignition) {
            ignPh_ += ignInc_;
            if (ignPh_ >= 1.0f) {
              ignPh_ -= 1.0f;
              ignEnv_ = ignLvl_ * (0.6f + 0.8f * rngN_[1].uni());
            }
            if (ignEnv_ > 1e-6f) {
              nz += ignEnv_ * rngN_[1].bi();
              ignEnv_ *= ignDecay_;
            }
          }
          nz *= std::min(rfG_, 5.0f);  // the AGC brings the background up through a fade (at most +14 dB)
          if (tune_ > 1e-4f) nz += tune_ * tuneScale_ * tuningAM();
          x0 = s + nz;
          if (P_.softMute) {
            smG_ += (smT_ - smG_) * kS_;
            x0 *= smG_;
          }
          if (band_ == Band::CB) {
            x0 = 0.5f * fastTanh(2.0f * x0);  // automatic noise limiter: clips ignition and static spikes
            x0 = squelch(x0);
          }
          break;
        }
        case Band::FM:
        case Band::FMMono: {
          if (P_.multipath && mpOn_) {
            const float g = multipathGain();
            x0 *= g;
            x1 *= g;
            const float burst = (1.0f - g) * 0.04f * noiseMul_;
            x0 += burst * rngN_[0].white();
            if (nch_ == 2) x1 += burst * rngN_[1].white();
          }
          cap_ += (capT_ - cap_) * kS_;  // below the threshold the noise captures the detector
          x0 *= cap_;
          x1 *= cap_;
          if (nch_ == 2) {
            blend_ += (blendT_ - blend_) * kS_;
            const float m = 0.5f * (x0 + x1), s = 0.5f * (x0 - x1) * blend_;
            x0 = m + s;
            x1 = m - s;
          }
          const float hz = hissLvl_ * (2.0f - cap_);
          x0 += hz * fmHiss(0);
          if (nch_ == 2) x1 += hz * fmHiss(1);
          if (clickP_ > 0 && rngN_[1].uni() < clickP_) startCrackle(0.15f * noiseMul_, 0.0003f, 0.001f);
          if (crEnv_ > 1e-6f) {
            const float c = crEnv_ * rngN_[1].bi();
            x0 += c;
            x1 += c;
            crEnv_ *= crDecay_;
          }
          if (tune_ > 1e-4f) {
            x0 += tune_ * 0.06f * rngT_.white();
            if (nch_ == 2) x1 += tune_ * 0.06f * rngT_.white();
          }
          break;
        }
        case Band::Weather:
        case Band::Scanner:
        case Band::TwoWayFM: {
          if (P_.multipath && mpOn_) {  // picket-fencing: the signal flutters as the radio moves
            const float g = multipathGain();
            x0 = x0 * g + (1.0f - g) * 0.05f * noiseMul_ * rngN_[0].white();
          }
          float nz = hissLvl_ * sqG_ * rngN_[0].white();
          if (tune_ > 1e-4f) {
            tGate_ += ((tGateOn_ ? 1.0f : 0.0f) - tGate_) * kFast_;
            nz += tune_ * (band_ == Band::Weather ? 0.07f : 0.05f) * tGate_ * rngT_.white();
          }
          x0 = squelch(x0) + nz;
          break;
        }
        case Band::HD:
        case Band::DAB:
        case Band::Satellite: {
          if (fmRelayLvl_ > 0.0f) {  // heard through an FM transmitter into an FM radio
            x0 += fmRelayLvl_ * fmHiss(0);
            if (nch_ == 2) x1 += fmRelayLvl_ * fmHiss(1);
          }
          if (tune_ > 1e-4f) {
            float t = band_ == Band::HD ? 0.02f * rngT_.white() : 0.0f;
            if (tBurstEnv_ > 1e-6f) {
              t += tBurstEnv_ * rngT_.white() * (0.5f + 0.5f * sinStep(tBurstPh_, tBurstInc_));
              tBurstEnv_ *= tBurstDecay_;
            }
            x0 += tune_ * t;
            x1 += tune_ * t;
          }
          break;
        }
        case Band::Direct: break;
      }

      if (P_.whine && whineLvl_ > 1e-7f) {
        const float ph = sinStep(whinePh_, whineInc_);
        const float wv = whineLvl_ * (ph + 0.3f * ph * ph * ph);
        x0 += wv;
        x1 += wv;
      }

      // ---- receiver bandwidth ----
      float xs[2] = {x0, x1};
      for (int c = 0; c < nch_; ++c) {
        float v = xs[c];
        if (rxHp_[c].active) v = rxHp_[c].process(v);
        for (int k = 0; k < rxLpN_; ++k) v = rxLp_[c][k].process(v);
        xs[c] = v;
      }

      // ---- AGC / compression (linked) ----
      if (P_.agc > 0) {
        // Detects mean square (not peaks), so it rides the program's level rather than its spikes.
        const float d0 = agcSc_[0].active ? agcSc_[0].process(xs[0]) : xs[0];
        float p = d0 * d0;
        if (nch_ == 2) {
          const float d1 = agcSc_[1].active ? agcSc_[1].process(xs[1]) : xs[1];
          p = std::max(p, d1 * d1);
        }
        if (p > agcEnv_) {
          agcEnv_ += agcA_ * (p - agcEnv_);
          agcHang_ = agcHangN_;
        } else if (agcHang_ > 0) {
          --agcHang_;  // hang AGC: holds the gain between words, then lets go (noise rises in pauses)
        } else {
          agcEnv_ += agcR_ * (p - agcEnv_);
        }
        agcG_ += (agcGT_ - agcG_) * kAgcS_;
        xs[0] *= agcG_;
        xs[1] *= agcG_;
      }
      // DSP noise reduction (modern ham rigs): on the audio after the AGC, as in the radios themselves
      if (nrOn_) {
        const float tn = 0.04f * tune_ * tuneScale_;  // the hiss between stations
        nr_.setNoiseVar((staticLvl_ * staticLvl_ + tn * tn) * (P_.agc > 0 ? agcG_ * agcG_ : 1.0f));
        xs[0] = nr_.process(xs[0]);
      }

      // ---- tone and bass knobs ----
      for (int c = 0; c < nch_; ++c) {
        if (toneSh_[c].active) xs[c] = toneSh_[c].process(xs[c]);
        if (bassSh_[c].active) xs[c] = bassSh_[c].process(xs[c]);
      }

      // ---- amplifier ----
      const float h = std::max(0.05f, P_.headroom * headroomScale_ * (1.0f - sagK_ * sagEnv_));
      float peakOut = 0.0f;
      for (int c = 0; c < nch_; ++c) {
        xs[c] = amp(xs[c], h);
        peakOut = std::max(peakOut, std::fabs(xs[c]));
      }
      sagEnv_ += (peakOut > sagEnv_ ? sagA_ : sagR_) * (peakOut - sagEnv_);
      if (mbAmt_ > 0.0f) {  // dying battery: supply ripple "motorboating" on loud bass
        mbLp_ += 0.002f * (0.5f * (xs[0] + xs[nch_ - 1]) - mbLp_);
        const float lvl = std::fabs(mbLp_) * 8.0f;
        mbEnv_ += (lvl > mbEnv_ ? 0.01f : 0.0005f) * (lvl - mbEnv_);
        mbPh_ += mbInc_;
        if (mbPh_ > kTwoPiF) mbPh_ -= kTwoPiF;
        const float mb = 1.0f - mbAmt_ * clampf(mbEnv_, 0.0f, 1.0f) * (0.5f + 0.5f * std::sin(mbPh_));
        xs[0] *= mb;
        xs[1] *= mb;
      }
      float humV = 0.0f;
      if (hum_.on) {
        humV = hum_.next() * P_.humLevel;
        if (P_.hum == Hum::Vibrator) {  // the vibrator's contacts switching: a raspy burst each half cycle
          if (hum_.edge) vibEnv_ = 1.0f;
          if (vibEnv_ > 1e-4f) {
            humV += 0.7f * P_.humLevel * vibEnv_ * rngN_[1].white();
            vibEnv_ *= vibDecay_;
          }
        }
      }
      for (int c = 0; c < nch_; ++c) xs[c] += humV + ampHiss_ * rngN_[c].white();

      // ---- speaker and cabinet ----
      for (int c = 0; c < nch_; ++c) {
        float v = xs[c];
        if (spkHp1_[c].active) v = spkHp1_[c].process(v);
        if (spkHp2_[c].active) v = spkHp2_[c].process(v);
        if (P_.excursion > 0.0f) {
          excLp_[c] += excA_ * (v - excLp_[c]);
          const float lo = excLp_[c];
          const float k = 1.0f + 2.5f * P_.excursion * excDrive_;
          v = (v - lo) + fastTanh(lo * k) / k;
        }
        if (spkLp_[c].active) v = spkLp_[c].process(v);
        for (int k = 0; k < P_.peakCount; ++k) v = spkPk_[c][k].process(v);
        if (boxD_ > 0) {
          const float r = box_[c].read(boxD_);
          boxLp_[c] += boxLpA_ * (r - boxLp_[c]);
          box_[c].write(v + P_.boxFb * boxLp_[c]);
          v += P_.boxMix * boxLp_[c];
        }
        xs[c] = v;
      }

      // ---- stereo width ----
      float L, R;
      if (nch_ == 2) {
        const float m = 0.5f * (xs[0] + xs[1]), s = 0.5f * (xs[0] - xs[1]) * P_.stereoWidth;
        L = m + s;
        R = m - s;
      } else {
        L = R = xs[0];
      }

      // ---- room ----
      if (fdn_.on || slapG_ > 0.0f) {
        const float mono = 0.5f * (L + R);
        if (fdn_.on) {
          float wl, wr;
          fdn_.process(mono, wl, wr);
          L += wl * roomGain_;
          R += wr * roomGain_;
        }
        if (slapG_ > 0.0f) {
          slap_.write(mono);
          slapLp_ += slapLpA_ * (slap_.read(slapD_) - slapLp_);
          const float e = slapLp_ * slapG_ * roomGain_;
          L += e;
          R += e;
        }
      }
      if (rumbleLvl_ > 0.0f) {
        brown_ = 0.997f * brown_ + 0.05f * rngN_[0].bi();
        rumble1_ += rumbleA_ * (brown_ - rumble1_);
        rumble2_ += rumbleA_ * (rumble1_ - rumble2_);
        const float rb = rumble2_ * rumbleLvl_ * roomGain_;
        L += rb;
        R += rb;
      }

      outL[i] = L * outGain_;
      outR[i] = R * outGain_;
    }
  }

 private:
  static inline float sinStep(float& ph, float inc) {
    ph += inc;
    if (ph > float(kPi)) ph -= kTwoPiF;
    return std::sin(ph);
  }

  Room effectiveRoom(const Adjustments& a) const {
    if (a.room >= 0 && a.room < int(Room::Count)) return Room(a.room);
    return info_ ? info_->defaultRoom : Room::None;
  }

  inline float fmHiss(int c) {  // slightly bright hiss (FM noise after de-emphasis)
    const float w = rngN_[c].white();
    const float y = w - 0.6f * hissPrev_[c];
    hissPrev_[c] = w;
    return y;
  }

  inline float multipathGain() {
    mpPh_ += mpInc_;
    if (mpPh_ > kTwoPiF) mpPh_ -= kTwoPiF;
    const float f = 0.5f + 0.5f * std::sin(mpPh_);
    const float g = 1.0f - mpDepth_ * f * f;
    mpG_ += (g - mpG_) * kS_ * 4.0f;
    return mpG_;
  }

  // Squelch gate (narrowband FM, CB): ramps the audio and adds the burst of noise as it opens or closes.
  inline float squelch(float x) {
    sqG_ += (sqT_ - sqG_) * kFast_;
    float y = x * sqG_;
    if (tailEnv_ > 1e-6f) {
      y += tailEnv_ * rngN_[1].white();
      tailEnv_ *= tailDecay_;
    }
    return y;
  }

  // Squelch events (control rate). A weak signal drops below the squelch for a moment, at random (rate, per
  // second, from how weak the signal is at the time). And as at the end of a transmission, the squelch may
  // close in a pause of the program (pauseRate, per second of pauses), with its noise burst, and opens again
  // when the program comes back: it never cuts into a word on a good signal.
  void squelchTick(float dt, float rate, float pauseRate, float closedMin, float closedMax, float sqrtNoise) {
    if (!sqClosed_) {
      const bool fade = rng_.uni() < rate * dt;
      const bool pause = !fade && progPause_ && pauseRate > 0.0f && rng_.uni() < 4.0f * pauseRate * dt;
      if (fade || pause) {
        sqClosed_ = true;
        sqPause_ = pause;
        sqElapsed_ = 0.0f;
        sqTimer_ = rng_.range(closedMin, closedMax);
        sqT_ = 0.0f;
        tailEnv_ = 0.25f * sqrtNoise;
        tailDecay_ = float(std::exp(-1.0 / (0.06 * fs_)));
      }
    } else {
      sqTimer_ -= dt;
      sqElapsed_ += dt;
      if (sqTimer_ <= 0.0f || (sqPause_ && !progPause_ && sqElapsed_ > 0.12f)) {
        sqClosed_ = false;
        sqT_ = 1.0f;
        tailEnv_ = 0.1f * sqrtNoise;
        tailDecay_ = float(std::exp(-1.0 / (0.015 * fs_)));
      }
    }
  }

  void startCrackle(float scale, float tauMin, float tauMax) {
    const float a = scale * rng_.expo();
    if (a > crEnv_) {
      crEnv_ = a;
      const float tau = rng_.range(tauMin, tauMax);
      crDecay_ = float(std::exp(-1.0 / (double(tau) * fs_)));
    }
  }

  float tuningAM() {  // between stations: static, crackle, a whistle sweeping across the dial
    float t = 0.04f * rngT_.white();
    t += tSweepAmt_ * sinStep(tSweepPh_, tSweepInc_);
    if (rngT_.uni() < tCrackP_) tBurstEnv_ = std::max(tBurstEnv_, 0.08f * rngT_.expo());
    if (tBurstEnv_ > 1e-6f) {
      t += tBurstEnv_ * rngT_.bi();
      tBurstEnv_ *= tCrackDecay_;
    }
    return t;
  }

  float amp(float x, float h) {
    float y = x * driveGain_;
    switch (P_.amp) {
      case Amp::Crystal:  // square-law diode detection, no amplifier
        y = clampf(y + 0.3f * y * y, -1.5f, 1.5f);
        break;
      case Amp::Tube:
        y = (fastTanh(y + P_.asym) - tubeT_) * tubeNorm_;
        y = h * fastTanh(y / h);
        break;
      case Amp::Transistor:
        if (crossEff_ > 0.0f) y = y - crossEff_ * fastTanh(y / crossEff_);
        y = h * kneeClip(y / h);
        break;
      case Amp::IC: y = h * kneeClip(y / h); break;
      case Amp::Clean: y = (1.2f * h) * kneeClip(y / (1.2f * h)); break;
    }
    return y * driveComp_;
  }

  void designStatic() {
    const double fs = fs_;
    FixedFilters F;
    designFixedFilters(P_, fs, F);
    rxLpN_ = F.rxLpN;
    for (int c = 0; c < 2; ++c) {
      rxHp_[c] = F.rxHp;
      for (int k = 0; k < 4; ++k) rxLp_[c][k] = F.rxLp[k];
      spkHp1_[c] = F.spkHp1;
      spkHp2_[c] = F.spkHp2;
      spkLp_[c] = F.spkLp;
      for (int k = 0; k < kMaxPeaks; ++k) spkPk_[c][k] = F.pk[k];
    }
    agcA_ = float(1.0 - std::exp(-1.0 / (std::max(0.5f, P_.agcAttackMs) * 0.001 * fs)));
    for (int c = 0; c < 2; ++c) {  // digital gadgets limit what their speaker can play, not the bass it drops
      if (band_ == Band::Direct && P_.spkFs > 0)
        agcSc_[c].highpass(fs, P_.spkFs, 0.7);
      else
        agcSc_[c].off();
    }
    agcR_ = float(1.0 - std::exp(-1.0 / (std::max(5.0f, P_.agcReleaseMs) * 0.001 * fs)));
    agcHangN_ = std::max(0, int(P_.agcHangMs * 0.001 * fs));
    nrOn_ = P_.dspNr > 0.0f && nch_ == 1;
    nr_.setAmount(P_.dspNr);
    if (nrOn_) {  // the hiss reaches the noise reduction through the receiver filters
      Biquad f[5];
      int nf = 0;
      f[nf++] = rxHp_[0];
      for (int k = 0; k < rxLpN_ && nf < 5; ++k) f[nf++] = rxLp_[0][k];
      nr_.setShape(f, nf);
    }
    txK_ = 1.0f + 5.0f * clampf(P_.txProcess, 0.0f, 1.0f);
    excA_ = float(1.0 - std::exp(-2.0 * kPi * std::max(80.0f, P_.spkFs * 1.5f) / fs));
    boxD_ = std::min(box_[0].size - 2, boxDelaySamples(P_, fs));
    hum_.build(P_.hum, mains_, fs);
    // Gadgets that play the internet stream directly get the network as their "reception".
    // HD radios on a sub-channel get its lower bitrate.
    float q = P_.codecQuality;
    codecKind_ = P_.codec;
    if (P_.codec == Codec::None && band_ == Band::Direct) {
      codecKind_ = Codec::Stream;
      q = 1.0f;
    } else if (hdSub_ && P_.codec != Codec::HDSub) {
      codecKind_ = Codec::HDSub;
      q = clampf(0.45f * P_.codecQuality, 0.2f, 0.5f);
    }
    codecOn_ = codecKind_ != Codec::None;
    streamQ_ = 1.0f;
    if (codecOn_) codec_.configure(codecKind_, q, nch_ == 2);
    anaDelay_ = std::min(ana_[0].size - 2, codec_.latency() + 1);
    const double blendSec = std::max(0.01, double(P_.hdBlendSec));
    kBlendOut_ = float(1.0 - std::exp(-1.0 / (blendSec * fs)));        // digital -> analog
    kBlendIn_ = float(1.0 - std::exp(-1.0 / (1.6 * blendSec * fs)));   // analog -> digital, a bit slower
    tuneScale_ = band_ == Band::Shortwave ? 0.75f : (band_ == Band::SSB ? 0.6f : 1.0f);
    tSweepAmt_ = (band_ == Band::SSB || band_ == Band::CB) ? 0.0f : 0.015f;  // no squeal: SSB, CB channel knob
    tubeT_ = fastTanh(P_.asym);
    tubeNorm_ = 1.0f / std::max(0.2f, 1.0f - tubeT_ * tubeT_);
    // Band-specific oscillators.
    const float bw = P_.rxHigh > 0 ? P_.rxHigh : 4000.0f;
    whBase_[0] = std::min(rng_.range(1200.0f, 4000.0f), 0.85f * bw);
    whBase_[1] = std::min(rng_.range(700.0f, 3000.0f), 0.8f * bw);
    for (int k = 0; k < 2; ++k) whInc_[k] = float(2.0 * kPi * whBase_[k] / fs);
    const bool hf = band_ == Band::Shortwave || band_ == Band::SSB;
    // How the signal wanders: sky-wave fading over seconds on AM and shortwave, quicker "skip" on CB, very slow
    // on longwave; a slow drift of a few dB on FM, weather and scanner bands.
    const float ctlHz = float(fs) / float(kCtl);
    skyFade_.init(band_ == Band::Longwave ? 0.03f : (hf ? 0.22f : (band_ == Band::CB ? 0.6f : 0.09f)), ctlHz, rng_);
    fmFade_.init(0.07f, ctlHz, rng_);
    // The receiver's AGC holds the carrier's level over a range of tens of dB (none on a crystal set).
    const float agcRangeDb = P_.agc > 0.0f ? 14.0f + 26.0f * std::min(1.0f, P_.agc / 0.7f) : 0.0f;
    rfAgcMax_ = std::pow(10.0f, agcRangeDb / 20.0f);
    // No AGC holds the level perfectly: a deep fade still takes the station down a few dB (more on a weak AGC).
    rfAgcExp_ = P_.agc > 0.0f ? 0.6f + 0.3f * std::min(1.0f, P_.agc / 0.7f) : 0.0f;
    rfAgcAtt_ = float(1.0 - std::exp(-double(kCtl) / fs / 0.02));  // the gain comes down fast as the signal rises
    rfAgcRel_ = float(1.0 - std::exp(-double(kCtl) / fs / 0.25));  // and goes up more slowly through a fade
    carFade_.init(0.45f, ctlHz, rng_);
    flutter_.rateHz = 6.0f;
    whDrift_.rateHz = 0.3f;
    rpm_.rateHz = 0.15f;
    ignDecay_ = float(std::exp(-1.0 / (0.0004 * fs)));
    tCrackP_ = float(20.0 / fs);
    tCrackDecay_ = float(std::exp(-1.0 / (0.002 * fs)));
    tBurstDecay_ = float(std::exp(-1.0 / (0.04 * fs)));
    tBurstInc_ = float(2.0 * kPi * 25.0 / fs);
    // The keeper's analysis copies of the fixed filters (mono).
    shK_.init(fs);
    shRxHp_ = rxHp_[0];
    for (int k = 0; k < 4; ++k) shRxLp_[k] = rxLp_[0][k];
    shSpkHp1_ = spkHp1_[0];
    shSpkHp2_ = spkHp2_[0];
    shSpkLp_ = spkLp_[0];
    for (int k = 0; k < kMaxPeaks; ++k) shPk_[k] = spkPk_[0][k];
    shSc_ = agcSc_[0];
  }

  void designKnobFilters() {
    const double fs = fs_;
    for (int c = 0; c < 2; ++c) {
      if (std::fabs(tone_) < 0.01f)
        toneSh_[c].off();
      else if (tone_ < 0)
        toneSh_[c].highShelf(fs, 1800, 0.6, tone_ * 14.0f);
      else
        toneSh_[c].highShelf(fs, 2500, 0.6, tone_ * 7.0f);
      const float fb = clampf(P_.spkFs > 0 ? P_.spkFs * 1.4f : 120.0f, 90.0f, 350.0f);
      if (std::fabs(bass_) < 0.01f)
        bassSh_[c].off();
      else
        bassSh_[c].lowShelf(fs, fb, 0.7, bass_ * 9.0f);
    }
    designedTone_ = tone_;
    designedBass_ = bass_;
  }

  void configureRoom() {
    const RoomSpec s = roomSpec(room_);
    fdn_.configure(fs_, s);
    slapG_ = s.slapGain;
    slapD_ = s.slapMs > 0 ? std::max(1, std::min(slap_.size - 2, int(s.slapMs * 0.001 * fs_))) : 1;
    slap_.clear();
    slapLp_ = 0;
    rumbleBase_ = s.rumble;
  }

  void clearState(bool acquire) {
    warm_ = codecOn_ ? codec_.latency() : 0;
    for (int c = 0; c < 2; ++c) {
      rxHp_[c].reset();
      agcSc_[c].reset();
      for (auto& b : rxLp_[c]) b.reset();
      toneSh_[c].reset();
      bassSh_[c].reset();
      spkHp1_[c].reset();
      spkHp2_[c].reset();
      spkLp_[c].reset();
      for (auto& b : spkPk_[c]) b.reset();
      box_[c].clear();
      ana_[c].clear();
      boxLp_[c] = excLp_[c] = hissPrev_[c] = 0.0f;
    }
    codec_.reset();
    shK_.shelf.reset();
    shK_.hp.reset();
    shRxHp_.reset();
    for (auto& b : shRxLp_) b.reset();
    shSpkHp1_.reset();
    shSpkHp2_.reset();
    shSpkLp_.reset();
    for (auto& b : shPk_) b.reset();
    shSc_.reset();
    accIn_ = accRx_ = accAll_ = accSc_ = 0.0;
    msIn_ = msRx_ = msAll_ = msSc_ = 0.0;
    totIn_ = totRx_ = totAll_ = totSc_ = 0.0;
    keeperDb_ = 0.0f;
    keeperTicks_ = 0;
    inGain_ = levelT_ = 1.0f;
    outGain_ = makeup_;
    sel_.clear();
    fdn_.clear();
    slap_.clear();
    slapLp_ = brown_ = rumble1_ = rumble2_ = 0.0f;
    agcEnv_ = 0.0f;
    agcG_ = agcGT_ = 1.0f;
    sagEnv_ = mbLp_ = mbEnv_ = 0.0f;
    crEnv_ = ignEnv_ = tailEnv_ = tBurstEnv_ = 0.0f;
    lossOn_ = mpOn_ = sqClosed_ = sqPause_ = progPause_ = false;
    inFast_ = sqElapsed_ = 0.0f;
    blendAna_ = blendAnaT_ = 0.0f;
    digG_ = digT_ = 1.0f;
    sqG_ = sqT_ = 1.0f;
    tune_ = 0.0f;
    nr_.reset();
    carG_ = carT_ = 1.0f;
    agcHang_ = 0;
    vibEnv_ = 0.0f;
    // HD Radio: after a reset (new station) the radio plays analog FM, or nothing on HD2+, until it
    // locks onto the digital signal a few seconds later. Each station's analog/digital alignment differs.
    hdLocked_ = band_ != Band::HD || instantLock_ || !acquire;
    hdTimer_ = hdLocked_ ? 0.0f : acquireTime();
    if (band_ == Band::HD) {
      const float slipMs = P_.blendMisalignMs * rng_.range(0.5f, 1.0f);
      anaDelay_ = std::min(ana_[0].size - 2, codec_.latency() + 1 + int(slipMs * 0.001f * float(fs_)));
      if (!hdLocked_) {
        if (hdBlendOn_)
          blendAnaT_ = blendAna_ = 1.0f;
        else
          digT_ = digG_ = 0.0f;
      }
    }
  }

  float acquireTime() {
    const float base = P_.hdAcquireSec > 0.0f ? P_.hdAcquireSec : 4.5f;
    return base * rng_.range(0.85f, 1.2f) + (hdSub_ ? 0.6f : 0.0f);
  }

  void snapSmoothers() {
    carG_ = carT_;
    fadeG_ = fadeT_;
    rfAgcG_ = rfAgcT_;
    rfG_ = rfAgcG_;
    cap_ = capT_;
    blend_ = blendT_;
    anaWidth_ = anaWidthT_;
    smG_ = smT_;
    selTau_ = selTauT_;
    digG_ = digT_;
    sqG_ = sqT_;
    blendAna_ = blendAnaT_;
    agcG_ = agcGT_;
    mpG_ = 1.0f;
  }

  // Every kCtl samples: knob smoothing, reception models, events, meter.
  void controlTick(float tuningTarget) {
    const float dt = float(kCtl) * dt_;
    updateKeeper();
    rec_ += (adjT_.reception - rec_) * kKnob_;
    tone_ += (adjT_.tone - tone_) * kKnob_;
    bass_ += (adjT_.bass - bass_) * kKnob_;
    noise_ += (adjT_.noise - noise_) * kKnob_;
    drive_ += (adjT_.drive - drive_) * kKnob_;
    battV_ += ((battery_ ? batteryVolts(adjT_.battery) : 1.0f) - battV_) * kKnob_;
    if (std::fabs(tone_ - designedTone_) > 0.003f || std::fabs(bass_ - designedBass_) > 0.003f) designKnobFilters();

    // Room changes fade the wet signal out, swap, and fade back in.
    if (roomTarget_ != room_ && roomPhase_ == 0) roomPhase_ = 1;
    if (roomPhase_ == 1) {
      roomGain_ -= dt / 0.04f;
      if (roomGain_ <= 0.0f) {
        roomGain_ = 0.0f;
        room_ = roomTarget_;
        configureRoom();
        roomPhase_ = 2;
      }
    } else if (roomPhase_ == 2) {
      roomGain_ += dt / 0.08f;
      if (roomGain_ >= 1.0f) {
        roomGain_ = 1.0f;
        roomPhase_ = 0;
      }
    }

    tune_ += (clampf(tuningTarget, 0.0f, 1.0f) - tune_) * kTune_;
    const float w = clampf(1.0f - rec_ + P_.fragility, 0.0f, 1.0f);
    // How far the station's signal travels to get here (the reception knob alone): that, not how sensitive the
    // radio is, decides how much it fades. A strong local station stays steady on every radio.
    const float wPath = clampf(1.0f - rec_, 0.0f, 1.0f);
    noiseMul_ = std::exp2(2.0f * noise_);
    const float sqrtNoise = std::sqrt(noiseMul_);

    // Amplifier and battery.
    const float driveMul = std::exp2(2.0f * drive_);
    driveGain_ = P_.drive * driveMul;
    const float V = battV_;
    driveComp_ = std::pow(driveMul, -0.9f) * (battery_ ? (0.55f + 0.45f * V) : 1.0f);
    headroomScale_ = battery_ ? V : 1.0f;
    sagK_ = battery_ ? (0.08f + 0.9f * (1.0f - V)) : 0.04f;
    crossEff_ = P_.crossover * (1.0f + 2.5f * (1.0f - V));
    mbAmt_ = (battery_ && V < 0.7f) ? clampf((0.7f - V) / 0.15f, 0.0f, 1.0f) * 0.5f : 0.0f;
    excDrive_ = driveMul * (battery_ ? (2.0f - V) : 1.0f);
    const float noiseUp = std::max(0.0f, noise_);
    ampHiss_ = P_.hiss * noiseMul_ + 0.006f * noiseUp * noiseUp;  // audible on every radio, even digital
    rumbleLvl_ = rumbleBase_ * sqrtNoise;
    if (P_.agc > 0.0f)
      agcGT_ = clampf(std::pow(kAgcTarget / std::max(std::sqrt(2.0f * agcEnv_), 1e-3f), P_.agc), 0.25f, 4.0f);

    float meter = 1.0f;
    switch (band_) {
      case Band::AM:
      case Band::Longwave:
      case Band::Shortwave:
      case Band::CB:
      case Band::SSB: {
        const bool sw = band_ == Band::Shortwave, lw = band_ == Band::Longwave;
        const bool cb = band_ == Band::CB, ssb = band_ == Band::SSB;
        const bool hf = sw || ssb;  // shortwave propagation
        // How steady the signal is: a strong local station barely moves; a weak or distant one (sky wave at night,
        // shortwave, CB "skip") swings by tens of dB, towards Rayleigh fading, smoothly and at random.
        // (Steady part over scattered part, in dB: 18 holds within about a dB, 8 dips now and then, 0 and below
        // fades deep and often.) Shortwave always fades a little; longwave hardly at all.
        float steadyDb, swingDb;
        if (hf)
          steadyDb = 14.0f, swingDb = 26.0f;
        else if (lw)
          steadyDb = 26.0f, swingDb = 16.0f;
        else if (cb)
          steadyDb = 14.0f, swingDb = 24.0f;
        else
          steadyDb = 22.0f, swingDb = 30.0f;
        const float kDb = steadyDb - swingDb * std::pow(wPath, 1.1f) * std::min(1.5f, P_.fadeAmt);
        fadeT_ = std::max(0.03f, skyFade_.tick(std::pow(10.0f, kDb * 0.1f)));
        if (hf) fadeT_ *= 1.0f - 0.35f * w * w * flutter_.tick(dt, rng_);
        // The receiver's AGC follows the carrier: through a fade it holds the station's level and brings the
        // background noise up with it, so the station sinks into the static and comes back out rather than its
        // volume going down and up. A fade deeper than the AGC's range takes the station down too. A crystal set
        // has no AGC: the station just gets quieter.
        if (rfAgcMax_ > 1.0f) {
          rfAgcT_ = std::min(rfAgcMax_, std::pow(fadeT_, -rfAgcExp_));
        } else {
          fadeT_ = std::min(fadeT_, 1.4f);
          rfAgcT_ = 1.0f;
        }
        rfAgcG_ += (rfAgcT_ - rfAgcG_) * (rfAgcT_ < rfAgcG_ ? rfAgcAtt_ : rfAgcRel_);
        float s0, sW, c0, cW, crk;
        if (sw) {
          s0 = 0.010f, sW = 0.12f, c0 = 2.0f, cW = 40.0f, crk = 0.07f;
        } else if (ssb) {
          s0 = 0.005f, sW = 0.10f, c0 = 1.5f, cW = 30.0f, crk = 0.06f;
        } else if (lw) {
          s0 = 0.003f, sW = 0.05f, c0 = 0.2f, cW = 8.0f, crk = 0.03f;
        } else if (cb) {
          s0 = 0.010f, sW = 0.11f, c0 = 1.0f, cW = 25.0f, crk = 0.06f;
        } else {
          s0 = 0.006f, sW = 0.10f, c0 = 0.3f, cW = 20.0f, crk = 0.05f;
        }
        staticLvl_ = (s0 + sW * std::pow(w, 1.5f)) * P_.staticAmt * noiseMul_;
        crackP_ = (c0 + cW * w) * P_.staticAmt * dt_;
        crackScale_ = crk * (0.4f + w) * noiseMul_;
        crashP_ = hf ? (0.05f + 0.6f * w) * dt_ : 0.0f;
        crashScale_ = 0.12f * (0.3f + w) * noiseMul_;
        float wl;
        if (sw)
          wl = 0.03f * std::pow(w, 1.5f) * (P_.syncDetector ? 0.4f : 1.0f);  // sync: one sideband, fewer whistles
        else if (ssb)
          wl = 0.0f;
        else if (lw)
          wl = 0.004f * w * w;
        else if (cb)
          wl = 0.0f;  // no steady tones on CB (listenable; nothing that could pass for a beep)
        else
          wl = 0.012f * w * w;
        whLvl_ = wl * P_.staticAmt * sqrtNoise;
        const float drift = (whDrift_.tick(dt, rng_) - 0.5f) * 80.0f;
        whInc_[0] = float(2.0 * kPi * (whBase_[0] + drift) / fs_);
        whInc_[1] = float(2.0 * kPi * (whBase_[1] - 0.6f * drift) / fs_);
        if (sw) {
          selPh_ += float(2.0 * kPi * 0.13) * dt;
          if (selPh_ > kTwoPiF) selPh_ -= kTwoPiF;
          const float tauMs = 0.35f + 0.9f * (1.0f + std::sin(selPh_));
          selTauT_ = tauMs * 0.001f * float(fs_);
          // The second path's strength and sign drift smoothly (a sudden flip would change the tone at a stroke).
          selDepth_ = (0.25f + 0.5f * w) * (P_.syncDetector ? 0.6f : 1.0f) *
                      clampf(2.0f * std::sin(selPh_ * 0.37f + 1.0f), -1.0f, 1.0f);
          selNorm_ = 1.0f / std::sqrt(1.0f + selDepth_ * selDepth_);
          if (!P_.syncDetector) {  // the carrier fades on its own; the envelope detector distorts as it does
            const float dc = std::min(0.75f, (0.15f + 0.6f * w) * P_.fadeAmt);
            carT_ = 1.0f - dc * (1.0f - std::min(1.0f, carFade_.tick(2.0f)));
          }
        }
        if (P_.softMute) {
          const float wi = w + (1.0f - fadeT_) * 0.6f;
          smT_ = 1.0f - 0.7f * clampf((wi - 0.35f) / 0.5f, 0.0f, 1.0f);
        }
        if (P_.ignition) {
          const float rpmHz = 30.0f + 15.0f * rpm_.tick(dt, rng_);
          ignInc_ = rpmHz * dt_;
          ignLvl_ = 0.03f * (0.3f + w) * noiseMul_;
        }
        if (cb) {  // the squelch closes more often in the fades
          const float wq = clampf(w - 0.8f * w * std::log10(std::max(fadeT_, 0.05f)), 0.0f, 1.0f);
          squelchTick(dt, 0.7f * std::max(0.0f, wq - 0.3f), 0.01f, 0.2f, 0.8f, sqrtNoise);
        }
        meter = (1.0f - w) * (0.35f + 0.65f * std::min(1.0f, fadeT_)) * (cb && sqClosed_ ? 0.5f : 1.0f);
        break;
      }
      case Band::FM:
      case Band::FMMono: {
        // A weak FM signal isn't steady either: it drifts by a few dB over seconds, so the hiss breathes, stereo
        // comes and goes and, near the edge, the noise takes over in bursts and the station drops back under it
        // (the FM threshold), as on a real tuner. A strong signal stays clean.
        const float env = fmFade_.tick(std::pow(10.0f, (16.0f - 10.0f * wPath) * 0.1f));
        const float wf = clampf(w - 0.7f * w * std::log10(std::max(env, 0.05f)), 0.0f, 1.0f);
        const float stereoAmt = nch_ == 2 ? smoothstep01((1.0f - wf - 0.3f) / 0.4f) : 0.0f;
        blendT_ = stereoAmt;
        hissLvl_ = (0.0006f + 0.05f * std::pow(wf, 2.2f)) * P_.staticAmt * noiseMul_ * (1.0f + 1.5f * stereoAmt);
        clickP_ = 40.0f * std::max(0.0f, wf - 0.55f) * dt_;
        capT_ = 1.0f - 0.5f * smoothstep01((wf - 0.8f) / 0.2f);
        updateMultipath(dt, w);
        meter = (1.0f - wf) * (mpOn_ ? 0.6f : 1.0f);
        break;
      }
      case Band::Weather:
      case Band::Scanner:
      case Band::TwoWayFM: {
        // The same slow drift as FM: the hiss breathes, and a weak signal opens and closes the squelch.
        const float env = fmFade_.tick(std::pow(10.0f, (16.0f - 10.0f * wPath) * 0.1f));
        const float wf = clampf(w - 0.8f * w * std::log10(std::max(env, 0.05f)), 0.0f, 1.0f);
        hissLvl_ = (0.002f + 0.08f * wf * wf) * P_.staticAmt * noiseMul_;
        if (band_ == Band::Scanner)
          squelchTick(dt, 0.8f * std::max(0.0f, wf - 0.2f), 0.03f, 0.3f, 1.0f, sqrtNoise);
        else if (band_ == Band::TwoWayFM)
          squelchTick(dt, 0.6f * std::max(0.0f, wf - 0.25f), 0.01f, 0.2f, 0.7f, sqrtNoise);
        else
          squelchTick(dt, std::max(0.0f, wf - 0.3f), 0.0f, 0.15f, 0.6f, sqrtNoise);
        if (P_.multipath) updateMultipath(dt, w);
        meter = (1.0f - wf) * (sqClosed_ ? 0.3f : 1.0f) * (mpOn_ ? 0.7f : 1.0f);
        break;
      }
      case Band::HD:
      case Band::DAB:
      case Band::Satellite: {
        // Over the air the signal drifts as on FM: digital reception holds until a fade takes it past the edge,
        // so dropouts and blends to analog come in the fades rather than at random.
        const float env = fmFade_.tick(std::pow(10.0f, (16.0f - 10.0f * wPath) * 0.1f));
        wDig_ = clampf(w - 0.7f * w * std::log10(std::max(env, 0.05f)), 0.0f, 1.0f);
        fmRelayLvl_ = P_.fmRelay * noiseMul_ * (1.0f + 4.0f * w * w);
        break;
      }
      case Band::Direct: break;
    }

    // Digital reception: HD acquisition, lost-signal events (blend to analog, drop out, or bubble).
    if (codecOn_) {
      const bool hd = band_ == Band::HD;
      float wT = 0.25f, dMin = 1.5f, dMax = 6.0f;
      switch (codecKind_) {
        case Codec::HD1: wT = 0.25f; dMin = 1.5f; dMax = 6.0f; break;
        case Codec::HDSub: wT = 0.2f; dMin = 0.2f; dMax = 1.5f; break;
        case Codec::DABPlus:
        case Codec::DABMP2: wT = 0.25f; dMin = 0.1f; dMax = 0.8f; break;
        case Codec::Satellite: wT = 0.3f; dMin = 0.5f; dMax = 3.0f; break;
        case Codec::Bluetooth: wT = 0.35f; dMin = 0.06f; dMax = 0.2f; break;
        case Codec::Stream: wT = 0.45f; dMin = 0.4f; dMax = 1.5f; break;  // rebuffering
        case Codec::None: break;
      }
      if (hd) {
        wT += P_.hdHold;  // how far into a weak signal this radio keeps its digital lock
        if (hdBlendOn_) {  // after falling back to analog, it takes a while to lock on again
          const float acq = P_.hdAcquireSec > 0.0f ? P_.hdAcquireSec : 4.5f;
          dMin = 0.35f * acq;
          dMax = 1.1f * acq;
        }
        if (tune_ > 0.3f) {  // tuning away loses the lock
          hdLocked_ = false;
          hdTimer_ = acquireTime();
        } else if (!hdLocked_) {  // it needs a few seconds, and enough signal, to lock
          if (w < wT + 0.35f) hdTimer_ -= dt;
          if (hdTimer_ <= 0.0f) {
            hdLocked_ = true;
            lossOn_ = false;
          }
        }
      }
      if (codecKind_ == Codec::Stream) {
        const float q = clampf(1.0f - (w - 0.3f) / 0.45f, 0.0f, 1.0f);
        if (std::fabs(q - streamQ_) > 0.02f || ((q >= 0.999f) != (streamQ_ >= 0.999f))) {
          streamQ_ = q;
          codec_.configure(Codec::Stream, q, nch_ == 2);
        }
      }
      const bool overAir = band_ == Band::HD || band_ == Band::DAB || band_ == Band::Satellite;
      const float rate = 3.0f * std::pow(std::max(0.0f, (overAir ? wDig_ : w) - wT), 1.5f);
      if (!hdLocked_) {
        lossOn_ = false;
      } else if (!lossOn_) {
        if (rng_.uni() < rate * dt) {
          lossOn_ = true;
          lossTime_ = rng_.range(dMin, dMax);
          lossElapsed_ = 0.0f;
          stutterTime_ = 0.0f;
        }
      } else {
        lossTime_ -= dt;
        if (lossTime_ <= 0.0f) lossOn_ = false;
      }
      if (hdBlendOn_) {
        blendAnaT_ = (!hdLocked_ || lossOn_) ? 1.0f : 0.0f;
        // the analog FM behind it breathes with the same drift as the digital signal
        anaWidthT_ = nch_ == 2 ? smoothstep01((1.0f - wDig_ - 0.3f) / 0.4f) : 0.0f;
        anaHissLvl_ =
            (0.0006f + 0.05f * std::pow(wDig_, 2.2f)) * P_.staticAmt * noiseMul_ * (1.0f + 1.5f * anaWidthT_);
        if (P_.multipath) updateMultipath(dt, w);
        digT_ = 1.0f;
      } else if (hd) {  // HD2..HD8: nothing behind the digital signal: silent until locked, mutes on loss
        if (!hdLocked_) {
          digT_ = 0.0f;
        } else if (lossOn_) {
          stutterTime_ -= dt;
          if (stutterTime_ <= 0.0f) {  // a brief stutter as the signal goes, then silence
            digT_ = (lossElapsed_ < 0.35f && rng_.uni() < 0.4f) ? 1.0f : 0.0f;
            stutterTime_ = rng_.range(0.06f, 0.2f);
          }
          lossElapsed_ += dt;
        } else {
          digT_ = 1.0f;
        }
      } else if (codecKind_ == Codec::DABPlus || codecKind_ == Codec::DABMP2) {
        if (lossOn_) {
          stutterTime_ -= dt;
          if (stutterTime_ <= 0.0f) {
            digT_ = rng_.uni() < 0.8f ? 1.0f : 0.0f;
            stutterTime_ = rng_.range(0.03f, 0.1f);
          }
        } else {
          digT_ = 1.0f;
        }
      } else {
        digT_ = lossOn_ ? 0.0f : 1.0f;
      }
      codec_.setCorrupt(lossOn_ && (codecKind_ == Codec::DABPlus || codecKind_ == Codec::DABMP2));
      meter = !hdLocked_ ? (1.0f - w) * 0.7f : (lossOn_ ? 0.15f : 1.0f - 0.6f * w);
    }

    // Car alternator whine (rises with weak signal and engine speed).
    if (P_.whine) {
      const float rpm = rpm_.tick(dt, rng_);
      whineInc_ = float(2.0 * kPi * (600.0 + 800.0 * rpm) / fs_);
      whineLvl_ = (0.0015f + 0.01f * w) * sqrtNoise;
    }

    // Tuning sounds.
    if (tune_ > 1e-4f) {
      tSweepT_ += dt * 0.6f;
      if (tSweepT_ > 1.0f) tSweepT_ -= 1.0f;
      const float sweepHz = 150.0f + 3500.0f * std::fabs(std::sin(float(kPi) * tSweepT_));
      tSweepInc_ = float(2.0 * kPi * sweepHz / fs_);
      tGateTimer_ -= dt;
      if (tGateTimer_ <= 0.0f) {
        if (band_ == Band::Weather || band_ == Band::Scanner || band_ == Band::TwoWayFM) {
          tGateOn_ = !tGateOn_;
          tGateTimer_ = tGateOn_ ? rngT_.range(0.2f, 0.8f) : rngT_.range(0.3f, 1.2f);
        } else {
          const bool hd = band_ == Band::HD;
          tBurstEnv_ = (hd ? 0.04f : 0.12f) * (0.5f + rngT_.uni());
          tGateTimer_ = hd ? rngT_.range(0.4f, 1.5f) : rngT_.range(0.15f, 0.7f);
        }
      }
      meter = meter + (0.05f + 0.1f * rngT_.uni() - meter) * tune_;
    }
    meter_ = clampf(meter, 0.0f, 1.0f);
  }

  // Loudness the program loses in this radio's fixed filters (dB, K-weighted). The AGC makes up part
  // of what its detector stops hearing: the receiver filters' loss, and its own sidechain filter's.
  float lossDb(double eIn, double eRx, double eAll, double eSc) const {
    const double rx = 10.0 * std::log10((eRx + 1e-20) / (eIn + 1e-20));
    const double spk = 10.0 * std::log10((eAll + 1e-20) / (eRx + 1e-20));
    const double sc = 10.0 * std::log10((eSc + 1e-20) / (eRx + 1e-20));
    return float(rx + spk - P_.agc * (rx + sc));
  }

  // Program level and loudness keeper, every control tick (silence is ignored: both hold).
  // Level: the chain works on the program at a fixed level (kRefLevel) and restores the stream's own
  // level at the output, so AGC, clipping and static sound the same on quiet and loud streams.
  // Keeper: calibration measures each radio's loudness on music and on speech; a bass-heavy song
  // loses more in a small speaker than talk does. The keeper measures the filter loss of the actual
  // program (about 2.5 s average) and slowly corrects the output for it, within -6..+9 dB. Knobs,
  // reception and noise don't move it.
  void updateKeeper() {
    const double eIn = accIn_, eRx = accRx_, eAll = accAll_, eSc = accSc_;
    accIn_ = accRx_ = accAll_ = accSc_ = 0.0;
    if (!keeperOn_) {
      totIn_ += eIn;
      totRx_ += eRx;
      totAll_ += eAll;
      totSc_ += eSc;
    }
    const bool warm = keeperTicks_ < warmTicks_;
    if (eIn > 1e-7 * kCtl) {
      ++keeperTicks_;
      const double a = std::max(aMs_, 1.0 / double(keeperTicks_));
      msIn_ += a * (eIn - msIn_);
      msRx_ += a * (eRx - msRx_);
      msAll_ += a * (eAll - msAll_);
      msSc_ += a * (eSc - msSc_);
      levelT_ = clampf(kRefLevel / std::max(1e-6f, float(std::sqrt(msIn_ / kCtl))), 0.125f, 8.0f);
      if (keeperOn_) {
        const float target =
            clampf(alpha_ * (sRef_ - lossDb(msIn_, msRx_, msAll_, msSc_)), kKeepMinDb, kKeepMaxDb);
        const float k = warm ? kKeepWarm_ : (target > keeperDb_ ? kKeepUp_ : kKeepDown_);
        keeperDb_ += (target - keeperDb_) * k;
      }
    }
    // A pause in the program (between words or songs), which a squelch hears as the end of a transmission.
    inFast_ += (float(eIn) - inFast_) * kPause_;
    progPause_ = msIn_ > 0.0 && inFast_ < 0.03f * float(msIn_);
    inGain_ += (levelT_ - inGain_) * (warm ? kKeepWarm_ : kLevel_);
    outGain_ = makeup_ * (keeperOn_ ? dbToGain(keeperDb_) : 1.0f) / inGain_;
  }

  void updateMultipath(float dt, float w) {
    if (!P_.multipath) return;
    if (!mpOn_) {
      const float rate = 3.0f * std::pow(std::max(0.0f, w - 0.08f), 1.5f);
      if (rng_.uni() < rate * dt) {
        mpOn_ = true;
        mpTime_ = rng_.range(0.3f, 1.5f);
        mpInc_ = float(2.0 * kPi * rng_.range(6.0f, 22.0f) / fs_);
        mpDepth_ = rng_.range(0.4f, 0.9f);
      }
    } else {
      mpTime_ -= dt;
      if (mpTime_ <= 0.0f) mpOn_ = false;
    }
  }

  // ---- configuration ----
  double fs_ = 48000;
  float dt_ = 1.0f / 48000.0f;
  int idx_ = 0;
  ProfileParams P_;
  const RadioProfileInfo* info_ = nullptr;
  Band band_ = Band::Direct;
  int nch_ = 1;
  bool battery_ = false;
  float makeup_ = 1.0f;
  int mains_ = 60;
  Adjustments adjT_;
  float rec_ = 0.85f, tone_ = 0, bass_ = 0, noise_ = 0, drive_ = 0, battV_ = 1.0f;
  float designedTone_ = 99.0f, designedBass_ = 99.0f;
  Room room_ = Room::None, roomTarget_ = Room::None;
  float roomGain_ = 1.0f;
  int roomPhase_ = 0;
  Rng rng_, rngN_[2], rngT_;
  int ctl_ = 0;
  float kS_ = 0, kFast_ = 0, kAgcS_ = 0, kKnob_ = 0, kTune_ = 0;
  float noiseMul_ = 1.0f;

  // ---- reception ----
  SmoothRandom flutter_, whDrift_, rpm_;
  Fading skyFade_, fmFade_;           // how the signal wanders (AM family; FM, weather and scanner bands)
  float fadeT_ = 1, fadeG_ = 1;
  float rfAgcT_ = 1, rfAgcG_ = 1, rfG_ = 1, rfAgcMax_ = 1, rfAgcExp_ = 0, rfAgcAtt_ = 0, rfAgcRel_ = 0;  // carrier AGC
  float capT_ = 1, cap_ = 1;          // FM below its threshold: the station drops back under the noise
  float wDig_ = 0;                    // a digital radio's weakness with the signal's drift
  float staticLvl_ = 0, crackP_ = 0, crackScale_ = 0, crashP_ = 0, crashScale_ = 0;
  float crEnv_ = 0, crDecay_ = 0;
  float whLvl_ = 0, whBase_[2] = {2000, 1500}, whPh_[2] = {0, 0}, whInc_[2] = {0, 0};
  DelayLine sel_;
  float selPh_ = 0, selDepth_ = 0, selNorm_ = 1, selTau_ = 20, selTauT_ = 20;
  float ignPh_ = 0, ignInc_ = 0, ignEnv_ = 0, ignLvl_ = 0, ignDecay_ = 0;
  float whinePh_ = 0, whineInc_ = 0, whineLvl_ = 0;
  float smT_ = 1, smG_ = 1;
  float blendT_ = 1, blend_ = 1;
  float hissLvl_ = 0, hissPrev_[2] = {0, 0};
  bool mpOn_ = false;
  float mpTime_ = 0, mpPh_ = 0, mpInc_ = 0, mpDepth_ = 0, mpG_ = 1;
  float clickP_ = 0;
  bool sqClosed_ = false, sqPause_ = false, progPause_ = false;
  float sqTimer_ = 0, sqElapsed_ = 0, sqT_ = 1, sqG_ = 1, tailEnv_ = 0, tailDecay_ = 0;
  float inFast_ = 0, kPause_ = 0;     // the program's level over about 60 ms, for pauses
  Fading carFade_;                    // shortwave carrier fading (envelope-detector distortion)
  float carT_ = 1, carG_ = 1;
  float txK_ = 1;                     // far-end transmitter processing
  float tuneScale_ = 1, tSweepAmt_ = 0.015f;

  // ---- digital ----
  StftCodec codec_;
  Codec codecKind_ = Codec::None;
  float streamQ_ = 1.0f;
  bool codecOn_ = false;
  bool lossOn_ = false;
  float lossTime_ = 0, stutterTime_ = 0;
  float digT_ = 1, digG_ = 1;
  float blendAnaT_ = 0, blendAna_ = 0;
  DelayLine ana_[2];
  int anaDelay_ = 1;
  float anaHissLvl_ = 0, anaWidthT_ = 1, anaWidth_ = 1;
  bool hdSub_ = false, hdBlendOn_ = false, hdLocked_ = true, instantLock_ = false;
  int warm_ = 0;  // warming()
  float hdTimer_ = 0, lossElapsed_ = 0;
  float kBlendIn_ = 0, kBlendOut_ = 0;
  float fmRelayLvl_ = 0;

  // ---- tuning ----
  float tune_ = 0;
  float tSweepT_ = 0, tSweepPh_ = 0, tSweepInc_ = 0;
  float tCrackP_ = 0, tCrackDecay_ = 0;
  float tBurstEnv_ = 0, tBurstDecay_ = 0, tBurstPh_ = 0, tBurstInc_ = 0;
  float tGate_ = 0, tGateTimer_ = 0;
  bool tGateOn_ = false;

  // ---- receiver, AGC, knobs ----
  Biquad rxHp_[2], rxLp_[2][4];
  int rxLpN_ = 0;
  float agcEnv_ = 0, agcA_ = 0, agcR_ = 0, agcG_ = 1, agcGT_ = 1;
  int agcHang_ = 0, agcHangN_ = 0;
  Biquad agcSc_[2];
  SpectralNr nr_;
  bool nrOn_ = false;
  Biquad toneSh_[2], bassSh_[2];

  // ---- amplifier ----
  float driveGain_ = 1, driveComp_ = 1, headroomScale_ = 1, sagK_ = 0.04f, crossEff_ = 0, mbAmt_ = 0, excDrive_ = 1;
  float sagEnv_ = 0, sagA_ = 0, sagR_ = 0;
  float mbLp_ = 0, mbEnv_ = 0, mbPh_ = 0, mbInc_ = 0;
  float tubeT_ = 0, tubeNorm_ = 1;
  float ampHiss_ = 0;
  HumOsc hum_;
  float vibEnv_ = 0, vibDecay_ = 0;

  // ---- speaker, cabinet ----
  Biquad spkHp1_[2], spkHp2_[2], spkLp_[2], spkPk_[2][kMaxPeaks];
  float excLp_[2] = {0, 0}, excA_ = 0;
  DelayLine box_[2];
  int boxD_ = 0;
  float boxLp_[2] = {0, 0}, boxLpA_ = 0;

  // ---- room ----
  Fdn fdn_;
  DelayLine slap_;
  int slapD_ = 1;
  float slapG_ = 0, slapLp_ = 0, slapLpA_ = 0;
  float rumbleBase_ = 0, rumbleLvl_ = 0, brown_ = 0, rumble1_ = 0, rumble2_ = 0, rumbleA_ = 0;

  // ---- loudness keeper ----
  KWeighting shK_;
  Biquad shRxHp_, shRxLp_[4], shSpkHp1_, shSpkHp2_, shSpkLp_, shPk_[kMaxPeaks], shSc_;
  double accIn_ = 0, accRx_ = 0, accAll_ = 0, accSc_ = 0, msIn_ = 0, msRx_ = 0, msAll_ = 0, msSc_ = 0, aMs_ = 0;
  double totIn_ = 0, totRx_ = 0, totAll_ = 0, totSc_ = 0;
  float sRef_ = 0, alpha_ = 0, keeperDb_ = 0, outGain_ = 1, inGain_ = 1, levelT_ = 1, kLevel_ = 0;
  float kKeepUp_ = 0, kKeepDown_ = 0, kKeepWarm_ = 0;
  int keeperTicks_ = 0, warmTicks_ = 1500;
  bool keeperOn_ = true;

  float meter_ = 1.0f;
};

// ------------------------------------------------------------------------------------------------
// Loudness calibration. Each radio plays a synthetic program with realistic peaks (music, then
// speech) and its output is matched to the original's K-weighted (BS.1770) loudness. Results are
// cached per sample rate: computed in the background at start-up, or on demand on the caller's
// thread for a radio that isn't ready yet.

struct CalSignal {
  std::vector<float> l[2], r[2];  // [0] music, [1] speech; each begins with `skip` warm-up frames
  int skip = 0;
};

struct CalCache {
  std::mutex m;
  std::map<long long, CalValue> values;  // key: see calKey
  std::map<int, bool> tableLoaded;       // sample rate -> the precomputed table's values are in `values`
  std::map<int, std::shared_ptr<const CalSignal>> signals;  // test programs by sample rate
};
CalCache& cal() {
  static CalCache* c = new CalCache();  // never destroyed (a background thread may outlive statics)
  return *c;
}
// One calibration per radio and sample rate; HD radios on a sub-channel (other codec, no analog
// blend) get their own.
long long calKey(double fs, int idx, bool sub) { return (long long)(fs + 0.5) * 4096 + idx * 2 + (sub ? 1 : 0); }

// Two test programs with realistic peaks, each 0.5 s warm-up plus about 2 s measured: music-like
// material (kick, bass, snare, hi-hat, chords; stereo) and speech-like material (formant-filtered
// voice pulses in syllables, with fricatives and a pause).
void makeCalSignal(double fs, CalSignal& sig) {
  const int pre = int(fs * 0.5), nMus = int(fs * 2.0), nSp = int(fs * 2.2);
  const int musN = pre + nMus, spN = pre + nSp;
  for (int k = 0; k < 2; ++k) {
    sig.l[k].assign(size_t(k == 0 ? musN : spN), 0.0f);
    sig.r[k].assign(size_t(k == 0 ? musN : spN), 0.0f);
  }
  sig.skip = pre;
  constexpr int kT = 4096;
  std::vector<float> st(kT + 1);
  for (int i = 0; i <= kT; ++i) st[size_t(i)] = float(std::sin(2.0 * kPi * i / kT));
  auto sine = [&st](double cycles) {
    const double f = (cycles - std::floor(cycles)) * kT;
    const int i = std::min(kT - 1, int(f));
    return st[size_t(i)] + (st[size_t(i + 1)] - st[size_t(i)]) * float(f - i);
  };
  auto softClip = [](float v) { return 0.98f * fastTanh(v / 0.98f); };
  Rng rng(20261211);
  const double nyq = fs * 0.45;

  // ---- music, 120 beats per minute ----
  {
    const double beat = 0.5;
    const double chords[2][3] = {{130.81, 164.81, 196.00}, {110.00, 130.81, 164.81}};
    const double roots[2] = {65.41, 55.0};
    const float kickDecay = float(std::exp(-1.0 / (0.12 * fs))), snDecay = float(std::exp(-1.0 / (0.09 * fs)));
    const float hatDecay = float(std::exp(-1.0 / (0.03 * fs)));
    const float bassA = float(1.0 - std::exp(-2.0 * kPi * 400.0 / fs));
    Biquad hatHp;
    hatHp.highpass(fs, 7000, 0.7);
    double kickPh = 0, sum = 0;
    float kickEnv = 0, snEnv = 0, hatEnv = 0, bassLp = 0;
    int lastBeat = -1, lastEighth = -1;
    for (int i = 0; i < musN; ++i) {
      const double t = i / fs;
      const int b = int(t / beat), e = int(t / (beat * 0.5));
      const double inBeat = t - b * beat, inEighth = t - e * beat * 0.5;
      const int bar = (b / 4) & 1;
      float L = 0, R = 0;
      const float padEnv = 0.8f + 0.2f * float(std::cos(t * 3.0));
      for (int k = 0; k < 3; ++k) {
        const double f = chords[bar][k];
        float v = 0;
        for (int h = 1; h <= 6 && f * h < nyq; ++h) v += sine(f * h * t + 0.13 * k) / float(h);
        const float pan = 0.3f + 0.2f * float(k);
        L += v * 0.05f * padEnv * (1.0f - pan);
        R += v * 0.05f * padEnv * pan;
      }
      {
        const double f = roots[bar];
        const float env = float(std::exp(-inEighth * 6.0));
        const float sq = sine(f * t) + 0.33f * sine(3.0 * f * t) + 0.2f * sine(5.0 * f * t);
        bassLp += bassA * (sq * env - bassLp);
        L += 0.35f * bassLp;
        R += 0.35f * bassLp;
      }
      if (b != lastBeat) {
        lastBeat = b;
        if ((b & 1) == 0) {
          kickEnv = 1.0f;
          kickPh = 0;
        } else {
          snEnv = 1.0f;
        }
      }
      if (e != lastEighth) {
        lastEighth = e;
        hatEnv = 1.0f;
      }
      if (kickEnv > 1e-4f) {
        kickPh += (45.0 + 80.0 * std::exp(-inBeat * 30.0)) / fs;
        const float k = 0.6f * kickEnv * sine(kickPh);
        L += k;
        R += k;
        kickEnv *= kickDecay;
      }
      const float wn = rng.bi();
      if (snEnv > 1e-4f) {
        const float s = 0.3f * snEnv * (0.7f * wn + 0.3f * sine(185.0 * t));
        L += s;
        R += s;
        snEnv *= snDecay;
      }
      const float hat = hatHp.process(wn) * hatEnv;
      hatEnv *= hatDecay;
      L += 0.06f * hat;
      R += 0.1f * hat;
      sig.l[0][size_t(i)] = L;
      sig.r[0][size_t(i)] = R;
      if (i >= pre) sum += double(L) * L + double(R) * R;
    }
    const float g = float(0.18 / std::sqrt(sum / (2.0 * nMus) + 1e-20));
    for (int i = 0; i < musN; ++i) {
      sig.l[0][size_t(i)] = softClip(sig.l[0][size_t(i)] * g);
      sig.r[0][size_t(i)] = softClip(sig.r[0][size_t(i)] * g);
    }
  }

  // ---- speech: voice pulses shaped like the long-term speech spectrum, with formant peaks per
  // syllable (vowels), fricative hiss, and phrase pauses ----
  {
    static const float vowels[6][3] = {{730, 1090, 2440}, {270, 2290, 3010}, {300, 870, 2240},
                                       {530, 1840, 2480}, {570, 840, 2410},  {640, 1190, 2390}};
    static const float formDb[3] = {9, 7, 5}, formBw[3] = {90, 120, 160};
    Biquad form[3], fric;
    auto setVowel = [&](const float* v) {
      for (int k = 0; k < 3; ++k) form[k].peak(fs, v[k], v[k] / formBw[k], formDb[k]);
    };
    setVowel(vowels[0]);
    fric.highpass(fs, 3500, 0.7);
    const float aG = float(1.0 - std::exp(-2.0 * kPi * 100.0 / fs));
    const float aG2 = float(1.0 - std::exp(-2.0 * kPi * 800.0 / fs));
    const float aTop = float(1.0 - std::exp(-2.0 * kPi * 5000.0 / fs));
    const float lipZero = float(std::exp(-2.0 * kPi * 500.0 / fs));
    float top = 0;
    const float fricDecay = float(std::exp(-1.0 / (0.03 * fs)));
    const float att = float(0.025 * fs), rel = float(0.04 * fs);
    float g1 = 0, g2 = 0, prevV = 0, f0a = 120, f0b = 120, amp = 1, fricEnv = 0;
    double ph = 0, sumV = 0;
    int sylPos = 0, sylLen = 0, gap = int(0.05 * fs), count = 0;
    std::vector<float> voice(size_t(spN), 0.0f), hiss(size_t(spN), 0.0f);
    for (int i = 0; i < spN; ++i) {
      if (sylPos >= sylLen) {
        if (gap > 0) {
          --gap;
        } else {  // next syllable
          sylLen = int(fs * rng.range(0.12f, 0.26f));
          sylPos = 0;
          setVowel(vowels[rng.next() % 6]);
          f0a = rng.range(98.0f, 140.0f);
          f0b = f0a * rng.range(0.85f, 1.1f);
          amp = rng.range(0.6f, 1.0f);
          if (rng.uni() < 0.4f) fricEnv = 1.0f;
        }
      }
      float pulse = 0;
      if (sylPos < sylLen) {
        const float u = float(sylPos) / float(sylLen);
        const float env = amp * std::min(1.0f, float(sylPos) / att) * std::min(1.0f, float(sylLen - sylPos) / rel);
        ph += (f0a + (f0b - f0a) * u) / fs;
        if (ph >= 1.0) {
          ph -= 1.0;
          pulse = env;
        }
        if (++sylPos >= sylLen) {
          ++count;
          gap = int(fs * (count % 5 == 0 ? rng.range(0.25f, 0.4f) : rng.range(0.03f, 0.08f)));
        }
      }
      g1 += aG * (pulse - g1);  // voice source: -6 dB per octave above 100 Hz, -12 above 800 Hz
      g2 += aG2 * (g1 - g2);
      const float lip = g2 - lipZero * prevV;  // radiation from the lips: +6 dB per octave above 500 Hz
      prevV = g2;
      float v = lip;
      for (auto& f : form) v = f.process(v);
      top += aTop * (v - top);  // gentle roll-off above 5 kHz
      voice[size_t(i)] = top;
      sumV += double(voice[size_t(i)]) * voice[size_t(i)];
      if (fricEnv > 1e-4f) {
        hiss[size_t(i)] = fricEnv * fric.process(rng.bi());
        fricEnv *= fricDecay;
      }
    }
    const float vRms = float(std::sqrt(sumV / spN + 1e-30));
    double sum = 0;
    for (int i = 0; i < spN; ++i) {
      voice[size_t(i)] += 0.5f * vRms * hiss[size_t(i)];
      sum += double(voice[size_t(i)]) * voice[size_t(i)];
    }
    const float g = float(0.14 / std::sqrt(sum / spN + 1e-30));
    for (int i = 0; i < spN; ++i) {
      const float v = softClip(voice[size_t(i)] * g);
      sig.l[1][size_t(i)] = v;
      sig.r[1][size_t(i)] = v;
    }
  }
}

std::shared_ptr<const CalSignal> calSignal(double fs) {
  CalCache& c = cal();
  const int rate = int(fs + 0.5);
  {
    std::lock_guard<std::mutex> lk(c.m);
    auto it = c.signals.find(rate);
    if (it != c.signals.end()) return it->second;
  }
  auto s = std::make_shared<CalSignal>();
  makeCalSignal(fs, *s);
  std::lock_guard<std::mutex> lk(c.m);
  auto& slot = c.signals[rate];
  if (!slot) slot = s;
  return slot;
}

// Copies the precomputed table's values for this rate into the cache, for every radio whose
// fingerprint still matches. Call with cal().m held.
void loadCalTableLocked(CalCache& c, double fs) {
  const int rate = int(fs + 0.5);
  if (c.tableLoaded[rate]) return;
  c.tableLoaded[rate] = true;
  const auto& defs = profileDefs();
  std::vector<uint32_t> prints(defs.size());
  for (size_t i = 0; i < defs.size(); ++i) prints[i] = profileFingerprint(defs[i]);
  for (const CalTableEntry* e = kCalTable; e->id; ++e) {
    if (e->rate != rate) continue;
    const int idx = profileIndex(e->id);
    if (idx < 0 || prints[size_t(idx)] != e->fingerprint) continue;
    CalValue v;
    v.makeup = e->makeup;
    v.sRef = e->sRef;
    v.alpha = e->alpha;
    c.values[calKey(fs, idx, e->sub != 0)] = v;
  }
}

// Loudness change (dB, K-weighted) from the program to the chain's output, after the warm-up.
// With the limiter, it measures what the listener hears after RadioDsp's final limiter.
float loudnessChange(Chain& ch, double fs, const std::vector<float>& l, const std::vector<float>& r, int skip,
                     bool keeper, bool withLimiter) {
  const int n = int(l.size());
  float oL[kBlock], oR[kBlock];
  KWeighting ki[2], ko[2];
  for (int c = 0; c < 2; ++c) {
    ki[c].init(fs);
    ko[c].init(fs);
  }
  Limiter lim;
  lim.init(fs);
  double pin = 0, pout = 0;
  bool counting = false;
  for (int off = 0; off < n; off += kBlock) {
    if (!counting && off >= skip) {
      counting = true;
      ch.setKeeper(keeper);  // restarts the filter-loss totals after the warm-up
    }
    const int m = std::min(kBlock, n - off);
    ch.process(l.data() + off, r.data() + off, oL, oR, m, 0.0f);
    for (int i = 0; i < m; ++i) {
      float a = oL[i], b = oR[i];
      if (withLimiter) lim.process(a, b);
      const float il = ki[0].process(l[size_t(off + i)]), ir = ki[1].process(r[size_t(off + i)]);
      const float ol = ko[0].process(a), orr = ko[1].process(b);
      if (counting) {
        pin += double(il) * il + double(ir) * ir;
        pout += double(ol) * ol + double(orr) * orr;
      }
    }
  }
  return float(10.0 * std::log10((pout + 1e-20) / (pin + 1e-20)));
}

// Measures the radio's loudness change G and filter loss S on music and on speech (keeper off), fits
// G = c + alpha * S through the two, and sets the makeup to the midpoint. A last pass with the keeper
// and the limiter, as heard, trims what is left.
CalValue measureCalibration(int idx, double fs, const CalSignal& sig, bool sub) {
  const auto& defs = profileDefs();
  CalValue v;
  if (idx < 0 || idx >= int(defs.size()) || defs[size_t(idx)].p.passthrough) return v;
  Chain ch;
  ch.init(fs, 0xC0FFEEu);
  ch.setInstantLock(true);  // measure HD radios as they sound once locked
  const int hdc = sub ? 2 : 0;
  const Adjustments adj;
  float G[2], S[2];
  for (int k = 0; k < 2; ++k) {
    ch.configure(idx, adj, 60, CalValue(), hdc);
    G[k] = loudnessChange(ch, fs, sig.l[k], sig.r[k], sig.skip, false, false);
    S[k] = ch.filterLoss();
  }
  const float dS = S[0] - S[1];
  v.alpha = std::fabs(dS) > 0.5f ? clampf((G[0] - G[1]) / dS, 0.0f, 2.0f) : 1.0f;
  v.sRef = 0.5f * (S[0] + S[1]);
  v.makeup = clampf(dbToGain(-0.5f * (G[0] + G[1])), 0.1f, 12.0f);
  float err = 0;
  for (int k = 0; k < 2; ++k) {
    ch.configure(idx, adj, 60, v, hdc);
    err += 0.5f * loudnessChange(ch, fs, sig.l[k], sig.r[k], sig.skip, true, true);
  }
  v.makeup = clampf(v.makeup * dbToGain(clampf(-err, -3.0f, 3.0f)), 0.1f, 16.0f);
  return v;
}

// The radio's calibration: from the cache, else the precomputed table, else measured now (on the
// calling thread, about 40 ms).
CalValue getCalibration(int idx, double fs, bool sub) {
  CalCache& c = cal();
  {
    std::lock_guard<std::mutex> lk(c.m);
    loadCalTableLocked(c, fs);
    auto it = c.values.find(calKey(fs, idx, sub));
    if (it != c.values.end()) return it->second;
  }
  const CalValue v = measureCalibration(idx, fs, *calSignal(fs), sub);
  std::lock_guard<std::mutex> lk(c.m);
  c.values[calKey(fs, idx, sub)] = v;
  return v;
}

struct Pending {
  int profile = 0;
  Adjustments adj;
  bool bypass = false;
  int mains = 60;
  int hdChannel = 0;
  CalValue cal;
};

// Rounds away a float's last bits, so that one-ulp differences between compilers and maths libraries
// do not change a fingerprint (steps of 1/512: far finer than anything that changes loudness).
uint32_t fingerprintBits(float v) {
  if (!std::isfinite(v)) return 0x7FC00000u;
  if (v == 0.0f) return 0;
  uint32_t b;
  std::memcpy(&b, &v, sizeof b);
  return (b + 0x2000u) & ~0x3FFFu;
}

struct Fingerprint {
  uint32_t h = 2166136261u;
  void add(uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      h ^= (v >> (8 * i)) & 0xFFu;
      h *= 16777619u;
    }
  }
  void f(float v) { add(fingerprintBits(v)); }
  void i(int v) { add(uint32_t(v)); }
};

}  // namespace

namespace dsp {

uint32_t profileFingerprint(const ProfileDef& d) {
  static_assert(sizeof(ProfileParams) == 244, "ProfileParams changed: add the new field to profileFingerprint");
  const ProfileParams& p = d.p;
  Fingerprint h;
  h.i(int(kCalVersion));
  h.i(int(d.info.band));
  h.i(d.info.stereo);
  h.i(d.info.batteryPowered);
  h.i(int(d.info.defaultRoom));
  h.i(p.passthrough);
  h.f(p.rxLow);
  h.f(p.rxHigh);
  h.i(p.rxOrder);
  h.f(p.stereoWidth);
  h.f(p.agc);
  h.f(p.agcAttackMs);
  h.f(p.agcReleaseMs);
  h.f(p.staticAmt);
  h.f(p.fadeAmt);
  h.f(p.fragility);
  h.i(p.multipath);
  h.i(p.ignition);
  h.i(p.whine);
  h.i(p.softMute);
  h.i(p.hdBlend);
  h.f(p.blendMisalignMs);
  h.f(p.hdAcquireSec);
  h.f(p.hdBlendSec);
  h.f(p.hdHold);
  h.f(p.fmRelay);
  h.i(int(p.codec));
  h.f(p.codecQuality);
  h.i(p.syncDetector);
  h.f(p.dspNr);
  h.f(p.agcHangMs);
  h.f(p.txProcess);
  h.i(int(p.amp));
  h.f(p.drive);
  h.f(p.crossover);
  h.f(p.headroom);
  h.f(p.asym);
  h.i(int(p.hum));
  h.f(p.humLevel);
  h.f(p.hiss);
  h.f(p.spkFs);
  h.f(p.spkQ);
  h.i(p.spkOrder);
  h.f(p.spkHigh);
  h.f(p.spkHighQ);
  h.i(p.peakCount);
  for (int k = 0; k < p.peakCount && k < kMaxPeaks; ++k) {
    h.f(p.peaks[k].hz);
    h.f(p.peaks[k].db);
    h.f(p.peaks[k].q);
  }
  h.f(p.excursion);
  h.f(p.boxMs);
  h.f(p.boxFb);
  h.f(p.boxMix);
  h.f(p.outTrim);
  return h.h;
}

std::vector<double> profileResponseDb(int idx, double fs, const std::vector<double>& hz) {
  const auto& defs = profileDefs();
  if (idx < 0 || idx >= int(defs.size())) return std::vector<double>(hz.size(), 0.0);
  return paramsResponseDb(defs[size_t(idx)].p, fs, hz);
}

std::vector<double> paramsResponseDb(const ProfileParams& P, double fs, const std::vector<double>& hz) {
  std::vector<double> out(hz.size(), 0.0);
  if (P.passthrough) return out;
  FixedFilters F;
  designFixedFilters(P, fs, F);
  std::vector<const Biquad*> fl = {&F.rxHp, &F.spkHp1, &F.spkHp2, &F.spkLp};
  for (int k = 0; k < F.rxLpN; ++k) fl.push_back(&F.rxLp[k]);
  for (int k = 0; k < P.peakCount && k < kMaxPeaks; ++k) fl.push_back(&F.pk[k]);
  const int D = boxDelaySamples(P, fs);
  const double a = 1.0 - std::exp(-2.0 * kPi * 5000.0 / fs);  // the reflections' one-pole low-pass
  for (size_t i = 0; i < hz.size(); ++i) {
    const double w = 2.0 * kPi * hz[i] / fs;
    double h2 = 1.0;
    for (const Biquad* b : fl) h2 *= b->magSq(w);
    if (D > 0) {  // H = 1 + mix*L*z^-D / (1 - fb*L*z^-D), L = a / (1 - (1-a) z^-1)
      const double dr = 1.0 - (1.0 - a) * std::cos(w), di = (1.0 - a) * std::sin(w);
      const double den = dr * dr + di * di;
      const double lr = a * dr / den, li = -a * di / den;
      const double er = std::cos(w * D), ei = -std::sin(w * D);
      const double xr = lr * er - li * ei, xi = lr * ei + li * er;  // L * z^-D
      const double qr = 1.0 - P.boxFb * xr, qi = -P.boxFb * xi;
      const double q2 = qr * qr + qi * qi;
      const double tr = P.boxMix * (xr * qr + xi * qi) / q2, ti = P.boxMix * (xi * qr - xr * qi) / q2;
      h2 *= (1.0 + tr) * (1.0 + tr) + ti * ti;
    }
    out[i] = 10.0 * std::log10(std::max(1e-30, h2));
  }
  return out;
}

std::vector<std::pair<int, bool>> calibrationVariants() {
  std::vector<std::pair<int, bool>> v;
  const auto& defs = profileDefs();
  for (int i = 0; i < int(defs.size()); ++i) {
    if (defs[size_t(i)].p.passthrough) continue;
    v.emplace_back(i, Chain::hdSubFor(i, 0));
    if (Chain::hdSubFor(i, 2) != Chain::hdSubFor(i, 0)) v.emplace_back(i, true);
  }
  return v;
}

CalValue measureRadioCalibration(int idx, double fs, bool sub) { return measureCalibration(idx, fs, *calSignal(fs), sub); }

void replaceProfileForTest(int idx, const ProfileDef& d) {
  setProfileDefForTest(size_t(idx), d);
  CalCache& c = cal();
  std::lock_guard<std::mutex> lk(c.m);
  for (const auto& r : c.tableLoaded)
    for (bool sub : {false, true}) c.values.erase(calKey(double(r.first), idx, sub));
}

bool tableCalibration(int idx, int rate, bool sub, CalValue& out) {
  const auto& defs = profileDefs();
  if (idx < 0 || idx >= int(defs.size())) return false;
  const uint32_t fp = profileFingerprint(defs[size_t(idx)]);
  const std::string& id = defs[size_t(idx)].info.id;
  for (const CalTableEntry* e = kCalTable; e->id; ++e) {
    if (e->rate == rate && (e->sub != 0) == sub && e->fingerprint == fp && id == e->id) {
      out.makeup = e->makeup;
      out.sRef = e->sRef;
      out.alpha = e->alpha;
      return true;
    }
  }
  return false;
}

}  // namespace dsp

// ------------------------------------------------------------------------------------------------

struct RadioDsp::Impl {
  double fs = 48000;
  Chain chains[2];
  int active = 0;
  bool xfading = false;
  float xpos = 0, xstep = 0;
  bool bypass = false;            // the user's bypass switch
  float dryMix = 1, dryStep = 0;  // 1 = the untouched input (bypass, or "original" once it has faded in)
  int mains = 60;
  Limiter lim;
  std::vector<float> inL, inR, aL, aR, bL, bR;

  std::mutex pm;
  Pending pend;
  std::atomic<bool> dirty{false};
  std::atomic<float> tuning{0.0f};
  std::atomic<bool> resetReq{false};
  std::atomic<float> meter{1.0f};
  std::atomic<int> hdLock{0};  // hdLockState()

  void publishMeters() {
    const Chain& c = chains[active];
    meter.store(bypass ? 1.0f : c.meter(), std::memory_order_relaxed);
    hdLock.store(!bypass && c.hdLocking() ? (c.hdSub() ? 2 : 1) : 0, std::memory_order_relaxed);
  }

  // Background calibration of radios that neither the cache nor the precomputed table holds (an
  // unusual sample rate): the rest of the selected radio's category, so browsing it stays instant.
  std::mutex calQm;
  std::vector<std::pair<int, bool>> calQueue;  // guarded by calQm
  bool calRunning = false;                     // guarded by calQm
  std::thread calThread;
  std::atomic<bool> calStop{false};

  bool wantDry() const { return bypass || (!xfading && chains[active].passthrough()); }

  // `fresh`: a reset (new station) came with these settings: a new HD radio acquires its signal.
  void apply(const Pending& p, bool fresh) {
    const bool wasBypassed = bypass;
    bypass = p.bypass;
    Chain& act = chains[active];
    const bool subChange = Chain::hdSubFor(p.profile, p.hdChannel) != act.hdSub();
    if (p.profile != act.profile() || p.mains != mains || subChange) {
      if (bypass && dryMix >= 1.0f) {
        act.configure(p.profile, p.adj, p.mains, p.cal, p.hdChannel, fresh);  // inaudible while bypassed
      } else {
        chains[1 - active].configure(p.profile, p.adj, p.mains, p.cal, p.hdChannel, fresh);
        xfading = true;
        xpos = 0.0f;
      }
      mains = p.mains;
    } else {
      act.setKnobs(p.adj);
      if (wasBypassed && !bypass && dryMix >= 1.0f) act.reset();  // it sat still while bypassed
    }
  }

  // When the table does not cover this sample rate: calibrates, in the background, the radios a listener is
  // likely to pick next. That is the same brand's models of this type (for a typical radio, the type's other
  // typical radios), not the whole type, which may hold hundreds.
  void queueNeighborCalibration(int idx) {
    const auto& defs = profileDefs();
    if (idx < 0 || idx >= int(defs.size())) return;
    static const std::map<std::string, std::vector<int>> groups = [&defs] {
      std::map<std::string, std::vector<int>> g;
      for (int i = 0; i < int(defs.size()); ++i)
        if (!defs[size_t(i)].p.passthrough)
          g[defs[size_t(i)].info.categoryId + '|' + defs[size_t(i)].info.brand].push_back(i);
      return g;
    }();
    const auto group = groups.find(defs[size_t(idx)].info.categoryId + '|' + defs[size_t(idx)].info.brand);
    if (group == groups.end()) return;
    std::vector<std::pair<int, bool>> want;
    {
      CalCache& c = cal();
      std::lock_guard<std::mutex> lk(c.m);
      loadCalTableLocked(c, fs);
      for (int i : group->second) {
        const bool sub0 = Chain::hdSubFor(i, 0), sub2 = Chain::hdSubFor(i, 2);
        if (!c.values.count(calKey(fs, i, sub0))) want.emplace_back(i, sub0);
        if (sub2 != sub0 && !c.values.count(calKey(fs, i, sub2))) want.emplace_back(i, sub2);
      }
    }
    if (want.empty()) return;
    bool start = false;
    {
      std::lock_guard<std::mutex> lk(calQm);
      for (const auto& w : want)
        if (std::find(calQueue.begin(), calQueue.end(), w) == calQueue.end()) calQueue.push_back(w);
      if (!calRunning) calRunning = start = true;
    }
    if (!start) return;
    if (calThread.joinable()) calThread.join();  // the last run has finished
    const double rate = fs;
    calThread = std::thread([this, rate]() {
      std::shared_ptr<const CalSignal> sig;
      for (;;) {
        std::pair<int, bool> t;
        {
          std::lock_guard<std::mutex> lk(calQm);
          if (calQueue.empty() || calStop.load()) {
            calQueue.clear();
            calRunning = false;
            break;
          }
          t = calQueue.front();
          calQueue.erase(calQueue.begin());
        }
        {
          std::lock_guard<std::mutex> lk(cal().m);
          if (cal().values.count(calKey(rate, t.first, t.second))) continue;
        }
        if (!sig) sig = calSignal(rate);
        const CalValue v = measureCalibration(t.first, rate, *sig, t.second);
        std::lock_guard<std::mutex> lk(cal().m);
        cal().values[calKey(rate, t.first, t.second)] = v;
      }
    });
  }
};

RadioDsp::RadioDsp(int sampleRate) : impl_(new Impl) {
  Impl& m = *impl_;
  m.fs = double(std::max(8000, std::min(384000, sampleRate)));
  m.chains[0].init(m.fs, 0x1234567u);
  m.chains[1].init(m.fs, 0x7654321u);
  m.xstep = float(1.0 / (0.05 * m.fs));
  m.dryStep = float(1.0 / (0.04 * m.fs));
  m.lim.init(m.fs);
  for (auto* v : {&m.inL, &m.inR, &m.aL, &m.aR, &m.bL, &m.bR}) v->assign(kBlock, 0.0f);
  const int orig = profileIndex(kOriginalProfileId);
  m.chains[0].configure(orig < 0 ? 0 : orig, Adjustments(), 60, CalValue(), 0);
}

RadioDsp::~RadioDsp() {
  Impl& m = *impl_;
  m.calStop.store(true);
  if (m.calThread.joinable()) m.calThread.join();
}

void RadioDsp::setSettings(const DspSettings& s) {
  Impl& m = *impl_;
  int idx = profileIndex(s.profileId);
  if (idx < 0) idx = std::max(0, profileIndex(kOriginalProfileId));
  Pending p;
  p.profile = idx;
  p.adj = sanitize(s.adj);
  p.bypass = s.bypass;
  p.mains = s.mainsHz == 50 ? 50 : 60;
  p.hdChannel = (s.hdChannel >= 2 && s.hdChannel <= 8) ? s.hdChannel : 0;
  if (!profileDefs()[size_t(idx)].p.passthrough) {
    p.cal = getCalibration(idx, m.fs, Chain::hdSubFor(idx, p.hdChannel));
    m.queueNeighborCalibration(idx);
  }
  {
    std::lock_guard<std::mutex> lk(m.pm);
    m.pend = p;
  }
  m.dirty.store(true, std::memory_order_release);
}

void RadioDsp::setTuning(float amount) {
  impl_->tuning.store(std::isfinite(amount) ? clampf(amount, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
}

void RadioDsp::reset() { impl_->resetReq.store(true); }

float RadioDsp::signalMeter() const { return impl_->meter.load(std::memory_order_relaxed); }
int RadioDsp::hdLockState() const { return impl_->hdLock.load(std::memory_order_relaxed); }

void RadioDsp::process(float* stereo, int frames) {
  Impl& m = *impl_;
  if (!stereo || frames <= 0) return;
  const bool fresh = m.resetReq.exchange(false);
  if (fresh) {
    m.chains[0].reset();
    m.chains[1].reset();
    m.lim.reset();
  }
  if (!m.xfading && m.dirty.load(std::memory_order_acquire)) {
    std::unique_lock<std::mutex> lk(m.pm, std::try_to_lock);
    if (lk.owns_lock()) {
      const Pending p = m.pend;
      m.dirty.store(false, std::memory_order_relaxed);
      lk.unlock();
      m.apply(p, fresh);
    }
  }
  if (!m.xfading && m.dryMix >= 1.0f && m.wantDry()) {
    m.lim.reset();
    m.publishMeters();
    return;  // bit-exact passthrough
  }
  const float tune = m.tuning.load(std::memory_order_relaxed);
  for (int off = 0; off < frames; off += kBlock) {
    const int n = std::min(kBlock, frames - off);
    float* io = stereo + 2 * size_t(off);
    float* inL = m.inL.data();
    float* inR = m.inR.data();
    float* aL = m.aL.data();
    float* aR = m.aR.data();
    for (int i = 0; i < n; ++i) {
      inL[i] = io[2 * i];
      inR[i] = io[2 * i + 1];
    }
    const int warmA = m.chains[m.active].warming();
    m.chains[m.active].process(inL, inR, aL, aR, n, tune);
    if (m.xfading) {
      float* bL = m.bL.data();
      float* bR = m.bR.data();
      const int warmB = m.chains[1 - m.active].warming();  // the crossfade starts when its sound does
      m.chains[1 - m.active].process(inL, inR, bL, bR, n, tune);
      for (int i = 0; i < n; ++i) {
        if (i >= warmB) m.xpos = std::min(1.0f, m.xpos + m.xstep);
        const float t = m.xpos;
        aL[i] += (bL[i] - aL[i]) * t;
        aR[i] += (bR[i] - aR[i]) * t;
      }
      if (m.xpos >= 1.0f) {
        m.active = 1 - m.active;
        m.xfading = false;
      }
    }
    const float dryTarget = m.wantDry() ? 1.0f : 0.0f;
    for (int i = 0; i < n; ++i) {
      float l = aL[i], r = aR[i];
      m.lim.process(l, r);
      if (m.dryMix != dryTarget && (m.dryMix < dryTarget || i >= warmA))  // fade in once the radio sounds
        m.dryMix = m.dryMix < dryTarget ? std::min(dryTarget, m.dryMix + m.dryStep)
                                        : std::max(dryTarget, m.dryMix - m.dryStep);
      if (m.dryMix > 0.0f) {
        l = clampf(l + (inL[i] - l) * m.dryMix, -1.0f, 1.0f);
        r = clampf(r + (inR[i] - r) * m.dryMix, -1.0f, 1.0f);
      }
      io[2 * i] = l;
      io[2 * i + 1] = r;
    }
  }
  m.publishMeters();
}

}  // namespace wd
