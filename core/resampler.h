// Stereo windowed-sinc resampler with a small adjustable speed (drift) factor, so the player can
// keep its buffer near the target when the station's clock and the sound card's clock differ.
#pragma once
#include <vector>

namespace wd {

class Resampler {
 public:
  void setRates(int inRate, int outRate);  // resets state when changed
  void setDrift(double factor);            // 1.0 nominal; clamped to 0.99..1.01
  void reset();
  // in: interleaved stereo frames at inRate. Appends interleaved stereo frames at outRate to out.
  void process(const float* in, int frames, std::vector<float>& out);
  int inRate() const { return in_; }
  int outRate() const { return out_; }

 private:
  void buildTable();
  int in_ = 0, out_ = 0;
  double drift_ = 1.0;
  double pos_ = 0;             // read position in hist_ (frames)
  std::vector<float> hist_;    // interleaved stereo history + new input
  std::vector<float> table_;   // phases x taps
  double cutoff_ = 1.0;
  static const int kTaps = 32;    // must be even
  static const int kPhases = 256;
};

}  // namespace wd
