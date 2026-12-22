// Compressed audio decoder: MP3 and AAC by the platform (AudioToolbox on Mac, Media Foundation on Windows), Ogg
// Vorbis by Berry Burst Radio's own code (ogg_vorbis.cpp), the same on both.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace wd {

enum class Codec { Unknown, MP3, AAC, Vorbis };  // AAC = ADTS framed (AAC-LC, HE-AAC v1/v2); Vorbis = in Ogg pages

struct PcmBlock {
  const float* data = nullptr;  // interleaved, -1..1
  int frames = 0;
  int channels = 0;             // 1 or 2 (more are mixed down to 2 by the decoder)
  int sampleRate = 0;
};

class Decoder {
 public:
  virtual ~Decoder() {}
  virtual bool open(Codec codec, std::string& err) = 0;
  // Feed elementary-stream bytes in any chunking (frames may be split across calls). Each decoded
  // block is passed to out(). Returns false only on an unrecoverable error; corrupt frames are skipped.
  virtual bool feed(const uint8_t* data, size_t len, const std::function<void(const PcmBlock&)>& out,
                    std::string& err) = 0;
  virtual void reset() = 0;  // discontinuity: drop partial frames and decoder state, keep the codec
  virtual std::string formatName() const = 0;  // "MP3", "AAC-LC", "HE-AAC" (once known), "Ogg Vorbis"
};

std::unique_ptr<Decoder> createDecoder(Codec codec);  // the decoder for that codec (open() it with the same codec)
const char* codecLabel(Codec codec);                   // "MP3", "AAC", "OGG", or "" when unknown

}  // namespace wd
