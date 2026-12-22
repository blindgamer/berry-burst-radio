// AAC encoder of the platform, for recordings saved as .m4a files (Mac: AudioToolbox; Windows: the AAC encoder
// that comes with Media Foundation). The .m4a file itself is written by core/recorder.cpp, the same on both.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace wd {

class AacEncoder {
 public:
  using Out = std::function<void(const uint8_t* frame, size_t bytes)>;  // one raw AAC-LC frame (1024 samples)
  virtual ~AacEncoder() {}
  // rate: 44100 or 48000 (both platforms' encoders take these); channels: 1 or 2; kbps: 96, 128, 160 or 192.
  virtual bool open(int rate, int channels, int kbps, std::string& err) = 0;
  // Interleaved float samples, -1..1, in any amount. Finished frames go to out().
  virtual bool encode(const float* pcm, int frames, const Out& out, std::string& err) = 0;
  // The end: what is still inside the encoder comes out (the last frame is padded with silence).
  virtual bool finish(const Out& out, std::string& err) = 0;
};

}  // namespace wd
