// Internal building blocks of the radio sound engine (not part of the public API).
// Header-only, portable C++17, no platform headers.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace wd {
namespace dsp {

constexpr double kPi = 3.14159265358979323846;
constexpr float kTwoPiF = 6.28318530717958647692f;

inline float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
inline float dbToGain(float db) { return std::pow(10.0f, db / 20.0f); }
inline float smoothstep01(float x) {
  x = clampf(x, 0.0f, 1.0f);
  return x * x * (3.0f - 2.0f * x);
}
// tanh approximation, accurate to ~2% and exact at 0 and the limits.
inline float fastTanh(float x) {
  if (x > 3.0f) return 1.0f;
  if (x < -3.0f) return -1.0f;
  const float x2 = x * x;
  return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
// Linear up to 0.8, quadratic knee, flat at 1.0 from 1.2 on.
inline float kneeClip(float u) {
  const float a = std::fabs(u);
  if (a <= 0.8f) return u;
  const float s = u > 0.0f ? 1.0f : -1.0f;
  if (a >= 1.2f) return s;
  const float d = a - 0.8f;
  return s * (a - d * d * 1.25f);  // (a-T) - (a-T)^2/(2k), k = 0.4
}

// xorshift32: fast, deterministic noise.
struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed = 0x9E3779B9u) : s(seed ? seed : 1u) {}
  inline uint32_t next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
  }
  inline float uni() { return float(next() >> 8) * (1.0f / 16777216.0f); }  // [0,1)
  inline float bi() { return uni() * 2.0f - 1.0f; }                          // [-1,1)
  inline float white() { return bi() * 1.7320508f; }                        // unit variance
  inline float range(float lo, float hi) { return lo + (hi - lo) * uni(); }
  inline float expo() { return -std::log(std::max(uni(), 1e-7f)); }          // mean 1
};

// Biquad, transposed direct form II, double precision (stable at low frequencies and high rates).
struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  double z1 = 0, z2 = 0;
  bool active = false;

  inline float process(float xf) {
    const double x = xf;
    const double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return float(y);
  }
  void reset() { z1 = z2 = 0; }
  void off() {
    b0 = 1;
    b1 = b2 = a1 = a2 = 0;
    active = false;
  }
  // |H|^2 at w = 2*pi*f/fs (1 when off).
  double magSq(double w) const {
    if (!active) return 1.0;
    const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
    const double br = b0 + b1 * c1 + b2 * c2, bi = -(b1 * s1 + b2 * s2);
    const double ar = 1.0 + a1 * c1 + a2 * c2, ai = -(a1 * s1 + a2 * s2);
    return (br * br + bi * bi) / std::max(1e-30, ar * ar + ai * ai);
  }
  static double clampFreq(double fs, double f) { return std::min(std::max(f, 5.0), fs * 0.45); }
  void setNorm(double nb0, double nb1, double nb2, double na0, double na1, double na2) {
    b0 = nb0 / na0;
    b1 = nb1 / na0;
    b2 = nb2 / na0;
    a1 = na1 / na0;
    a2 = na2 / na0;
    active = true;
  }
  void lowpass(double fs, double f, double q) {
    f = clampFreq(fs, f);
    const double w = 2 * kPi * f / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
    setNorm((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + al, -2 * c, 1 - al);
  }
  void highpass(double fs, double f, double q) {
    f = clampFreq(fs, f);
    const double w = 2 * kPi * f / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
    setNorm((1 + c) / 2, -(1 + c), (1 + c) / 2, 1 + al, -2 * c, 1 - al);
  }
  void bandpass(double fs, double f, double q) {  // 0 dB peak
    f = clampFreq(fs, f);
    const double w = 2 * kPi * f / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
    setNorm(al, 0, -al, 1 + al, -2 * c, 1 - al);
  }
  void peak(double fs, double f, double q, double db) {
    f = clampFreq(fs, f);
    const double A = std::pow(10.0, db / 40.0);
    const double w = 2 * kPi * f / fs, c = std::cos(w), al = std::sin(w) / (2 * q);
    setNorm(1 + al * A, -2 * c, 1 - al * A, 1 + al / A, -2 * c, 1 - al / A);
  }
  void lowShelf(double fs, double f, double q, double db) {
    f = clampFreq(fs, f);
    const double A = std::pow(10.0, db / 40.0);
    const double w = 2 * kPi * f / fs, c = std::cos(w), s = std::sin(w);
    const double al = s / (2 * q), sq = 2 * std::sqrt(A) * al;
    setNorm(A * ((A + 1) - (A - 1) * c + sq), 2 * A * ((A - 1) - (A + 1) * c), A * ((A + 1) - (A - 1) * c - sq),
            (A + 1) + (A - 1) * c + sq, -2 * ((A - 1) + (A + 1) * c), (A + 1) + (A - 1) * c - sq);
  }
  void highShelf(double fs, double f, double q, double db) {
    f = clampFreq(fs, f);
    const double A = std::pow(10.0, db / 40.0);
    const double w = 2 * kPi * f / fs, c = std::cos(w), s = std::sin(w);
    const double al = s / (2 * q), sq = 2 * std::sqrt(A) * al;
    setNorm(A * ((A + 1) + (A - 1) * c + sq), -2 * A * ((A - 1) + (A + 1) * c), A * ((A + 1) + (A - 1) * c - sq),
            (A + 1) - (A - 1) * c + sq, 2 * ((A - 1) - (A + 1) * c), (A + 1) - (A - 1) * c - sq);
  }
};

// Butterworth section Qs for even orders 2..8.
inline int butterworthQs(int order, double* qs) {
  order = std::max(2, std::min(8, order & ~1));
  const int n = order / 2;
  for (int k = 0; k < n; ++k) qs[k] = 1.0 / (2.0 * std::cos(kPi * (2.0 * k + 1.0) / (2.0 * order)));
  return n;
}

// One-pole low-pass smoother.
struct OnePole {
  float a = 1.0f, y = 0.0f;
  void setHz(double fs, double hz) { a = float(1.0 - std::exp(-2.0 * kPi * std::min(hz, fs * 0.45) / fs)); }
  void setTime(double fs, double seconds) {
    a = seconds <= 0 ? 1.0f : float(1.0 - std::exp(-1.0 / (seconds * fs)));
  }
  inline float process(float x) {
    y += a * (x - y);
    return y;
  }
};

// Circular delay line with fractional reads.
struct DelayLine {
  std::vector<float> buf;
  int size = 0, pos = 0;
  void init(int maxSamples) {
    size = std::max(4, maxSamples + 2);
    buf.assign(size_t(size), 0.0f);
    pos = 0;
  }
  void clear() {
    std::fill(buf.begin(), buf.end(), 0.0f);
    pos = 0;
  }
  inline void write(float x) {
    buf[size_t(pos)] = x;
    if (++pos >= size) pos = 0;
  }
  // Sample written `d` samples ago (d >= 1 is the previous one).
  inline float read(int d) const {
    int i = pos - d;
    while (i < 0) i += size;
    return buf[size_t(i)];
  }
  inline float readFrac(float d) const {
    const int di = int(d);
    const float fr = d - float(di);
    const float a = read(std::max(1, di)), b = read(std::max(1, di + 1));
    return a + (b - a) * fr;
  }
};

// Smooth random value in [0,1]: picks a new target every 1/rate seconds and glides to it.
struct SmoothRandom {
  float value = 0.5f, target = 0.5f, timer = 0.0f;
  float rateHz = 0.2f;
  inline float tick(float dt, Rng& rng) {
    timer -= dt;
    if (timer <= 0.0f) {
      timer = (0.5f + rng.uni()) / std::max(0.01f, rateHz);
      target = rng.uni();
    }
    const float k = 1.0f - std::exp(-dt * rateHz * 2.5f);
    value += (target - value) * k;
    return value;
  }
};

// How a radio signal's strength wanders on a changing path: a steady wave plus scattered waves that drift in and
// out of step (Rician fading; Rayleigh when nothing is steady). The scattered part is the sum of sinusoids of
// Jakes' model, so the strength moves continuously and randomly, with brief deep fades and broad peaks, never in
// steps or plateaus. tick() returns the received amplitude relative to the average (mean power 1). k is the steady
// part's power over the scattered part's: 30 is nearly steady, 1 swings by tens of dB, 0 is Rayleigh.
struct Fading {
  static constexpr int kN = 8;
  float ph[2][kN] = {}, inc[2][kN] = {};
  void init(float dopplerHz, float tickHz, Rng& rng) {
    const float twoPi = 6.2831853f;
    for (int b = 0; b < 2; ++b)
      for (int n = 0; n < kN; ++n) {
        const float alpha = twoPi * (float(n) + rng.uni()) / float(kN);  // arrival angle
        const float f = dopplerHz * (0.15f + 0.85f * std::fabs(std::cos(alpha)));
        inc[b][n] = twoPi * f / tickHz;
        ph[b][n] = twoPi * rng.uni();
      }
  }
  inline float tick(float k) {
    const float twoPi = 6.2831853f;
    float s[2] = {0.0f, 0.0f};
    for (int b = 0; b < 2; ++b)
      for (int n = 0; n < kN; ++n) {
        s[b] += std::cos(ph[b][n]);
        ph[b][n] += inc[b][n];
        if (ph[b][n] > twoPi) ph[b][n] -= twoPi;
      }
    const float scale = 1.0f / std::sqrt(float(kN));  // each branch: variance 1/2
    const float i = std::sqrt(std::max(0.0f, k)) + s[0] * scale, q = s[1] * scale;
    return std::sqrt((i * i + q * q) / (std::max(0.0f, k) + 1.0f));
  }
};

// ITU-R BS.1770 K-weighting (for loudness comparisons).
struct KWeighting {
  Biquad shelf, hp;
  void init(double fs) {
    {
      const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
      const double K = std::tan(kPi * f0 / fs), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
      const double a0 = 1.0 + K / Q + K * K;
      shelf.b0 = (Vh + Vb * K / Q + K * K) / a0;
      shelf.b1 = 2.0 * (K * K - Vh) / a0;
      shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
      shelf.a1 = 2.0 * (K * K - 1.0) / a0;
      shelf.a2 = (1.0 - K / Q + K * K) / a0;
      shelf.active = true;
    }
    {
      const double f0 = 38.13547087602444, Q = 0.5003270373238773;
      const double K = std::tan(kPi * f0 / fs), a0 = 1.0 + K / Q + K * K;
      hp.b0 = 1.0;
      hp.b1 = -2.0;
      hp.b2 = 1.0;
      hp.a1 = 2.0 * (K * K - 1.0) / a0;
      hp.a2 = (1.0 - K / Q + K * K) / a0;
      hp.active = true;
    }
    shelf.reset();
    hp.reset();
  }
  inline float process(float x) { return hp.process(shelf.process(x)); }
};

// Radix-2 complex FFT on separate real/imag arrays.
struct Fft {
  int n = 0;
  std::vector<float> cosT, sinT;
  std::vector<int> rev;
  void init(int size) {
    n = size;
    cosT.resize(size_t(n / 2));
    sinT.resize(size_t(n / 2));
    for (int k = 0; k < n / 2; ++k) {
      cosT[size_t(k)] = float(std::cos(2.0 * kPi * k / n));
      sinT[size_t(k)] = float(std::sin(2.0 * kPi * k / n));
    }
    rev.resize(size_t(n));
    int bits = 0;
    while ((1 << bits) < n) ++bits;
    for (int i = 0; i < n; ++i) {
      int r = 0;
      for (int b = 0; b < bits; ++b)
        if (i & (1 << b)) r |= 1 << (bits - 1 - b);
      rev[size_t(i)] = r;
    }
  }
  void transform(float* re, float* im, bool inverse) const {
    for (int i = 0; i < n; ++i) {
      const int j = rev[size_t(i)];
      if (j > i) {
        std::swap(re[i], re[j]);
        std::swap(im[i], im[j]);
      }
    }
    for (int len = 2; len <= n; len <<= 1) {
      const int half = len >> 1, step = n / len;
      for (int i = 0; i < n; i += len) {
        for (int j = 0; j < half; ++j) {
          const float wr = cosT[size_t(j * step)];
          const float wi = inverse ? sinT[size_t(j * step)] : -sinT[size_t(j * step)];
          const int a = i + j, b = a + half;
          const float br = re[b] * wr - im[b] * wi;
          const float bi = re[b] * wi + im[b] * wr;
          re[b] = re[a] - br;
          im[b] = im[a] - bi;
          re[a] += br;
          im[a] += bi;
        }
      }
    }
    if (inverse) {
      const float s = 1.0f / float(n);
      for (int i = 0; i < n; ++i) {
        re[i] *= s;
        im[i] *= s;
      }
    }
  }
};

}  // namespace dsp
}  // namespace wd
