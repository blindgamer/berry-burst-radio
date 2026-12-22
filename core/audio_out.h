// Audio output device (platform: AudioUnit on Mac, WASAPI shared mode on Windows).
#pragma once
#include <functional>
#include <string>

namespace wd {

class AudioOutput {
 public:
  // Fills `frames` interleaved stereo float frames. Called on the audio thread: must not block or allocate.
  using Render = std::function<void(float* stereo, int frames)>;
  virtual ~AudioOutput() {}
  virtual bool start(Render render, std::string& err) = 0;  // default output device
  virtual void stop() = 0;
  virtual int sampleRate() const = 0;      // rate render() is called at (valid after start)
  virtual std::string deviceName() const = 0;
};

}  // namespace wd
