// Windowed-sinc resampler (32 taps, 256 phases with linear interpolation between phases).
#include "resampler.h"

#include <algorithm>
#include <cmath>

namespace wd {

static const double kPi = 3.14159265358979323846;

static double besselI0(double x) {
  double sum = 1, term = 1;
  for (int k = 1; k < 30; ++k) {
    term *= (x / (2 * k)) * (x / (2 * k));
    sum += term;
  }
  return sum;
}

void Resampler::setRates(int inRate, int outRate) {
  if (inRate == in_ && outRate == out_) return;
  in_ = inRate;
  out_ = outRate;
  buildTable();
  reset();
}

void Resampler::setDrift(double f) { drift_ = std::min(1.01, std::max(0.99, f)); }

void Resampler::reset() {
  hist_.assign(kTaps * 2, 0.0f);  // kTaps frames of silence so the first output has history
  pos_ = kTaps / 2;
}

void Resampler::buildTable() {
  // Cutoff below the lower Nyquist, a little margin for the transition band.
  double ratio = (in_ > 0 && out_ > 0) ? double(out_) / double(in_) : 1.0;
  cutoff_ = std::min(1.0, ratio) * 0.92;
  const double beta = 8.0;
  const double i0b = besselI0(beta);
  table_.assign((size_t)(kPhases + 1) * kTaps, 0.0f);
  for (int ph = 0; ph <= kPhases; ++ph) {
    double frac = double(ph) / kPhases;
    double sum = 0;
    for (int t = 0; t < kTaps; ++t) {
      double x = (t - (kTaps / 2 - 1)) - frac;  // distance from the interpolation point
      double s = x == 0 ? cutoff_ : std::sin(kPi * x * cutoff_) / (kPi * x);
      double w = x / (kTaps / 2.0);
      double win = std::fabs(w) >= 1 ? 0 : besselI0(beta * std::sqrt(1 - w * w)) / i0b;
      table_[(size_t)ph * kTaps + (size_t)t] = (float)(s * win);
      sum += s * win;
    }
    if (sum != 0)
      for (int t = 0; t < kTaps; ++t) table_[(size_t)ph * kTaps + (size_t)t] = (float)(table_[(size_t)ph * kTaps + (size_t)t] / sum);
  }
}

void Resampler::process(const float* in, int frames, std::vector<float>& out) {
  if (in_ <= 0 || out_ <= 0 || frames <= 0) return;
  if (in_ == out_ && drift_ == 1.0) {
    // exact pass-through; keep the newest kTaps frames so a later switch to resampling is seamless
    out.insert(out.end(), in, in + frames * 2);
    hist_.insert(hist_.end(), in, in + frames * 2);
    if (hist_.size() > (size_t)kTaps * 2) hist_.erase(hist_.begin(), hist_.end() - kTaps * 2);
    pos_ = double(hist_.size() / 2);  // next output = the next input frame
    return;
  }
  hist_.insert(hist_.end(), in, in + frames * 2);
  const double step = double(in_) / double(out_) * drift_;
  const int half = kTaps / 2;
  size_t histFrames = hist_.size() / 2;
  // An output at position pos needs frames floor(pos) - (half-1) .. floor(pos) + half.
  while (true) {
    double ip = std::floor(pos_);
    size_t base = (size_t)ip;
    if (base + (size_t)half >= histFrames) break;
    double frac = pos_ - ip;
    double fph = frac * kPhases;
    int ph = (int)fph;
    float a = (float)(fph - ph);
    const float* t0 = &table_[(size_t)ph * kTaps];
    const float* t1 = t0 + kTaps;
    const float* h = &hist_[(base - (size_t)(half - 1)) * 2];
    float l = 0, r = 0;
    for (int t = 0; t < kTaps; ++t) {
      float c = t0[t] + a * (t1[t] - t0[t]);
      l += c * h[t * 2];
      r += c * h[t * 2 + 1];
    }
    out.push_back(l);
    out.push_back(r);
    pos_ += step;
  }
  // Drop history we no longer need (keep kTaps frames before the read position).
  size_t keepFrom = (size_t)std::max(0.0, std::floor(pos_) - kTaps);
  if (keepFrom > 0) {
    hist_.erase(hist_.begin(), hist_.begin() + (long)(keepFrom * 2));
    pos_ -= double(keepFrom);
  }
}

}  // namespace wd
