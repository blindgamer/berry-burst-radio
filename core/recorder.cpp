// Recordings: WAV, FLAC and AAC (.m4a) writers and the recording's own writing thread. See recorder.h.
// FLAC and the .m4a file format are written here, the same on Mac and Windows; only the AAC encoding itself comes
// from the platform (encoder.h).
#include "recorder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>

#include "platform.h"
#include "resampler.h"

namespace wd {

// ---------------------------------------------------------------------------------------------
// Words

std::string recordWhatTitle(RecordWhat w) {
  switch (w) {
    case RecordWhat::WhatYouHear: return "What you hear, with the radio sound";
    case RecordWhat::StationSound: return "The station without the radio sound";
    case RecordWhat::StreamAsSent: return "The station's stream exactly as sent (MP3, AAC or Ogg, nothing converted)";
  }
  return "";
}

std::string recordFormatTitle(RecordFormat f) {
  switch (f) {
    case RecordFormat::M4A: return "AAC in an .m4a file (small, plays almost anywhere)";
    case RecordFormat::FLAC: return "FLAC (lossless, about half the size of WAV)";
    case RecordFormat::WAV: return "WAV (uncompressed, the largest files)";
  }
  return "";
}

std::string durationWords(double seconds) {
  int64_t s = (int64_t)std::floor(std::max(0.0, seconds) + 0.5);
  int64_t h = s / 3600, m = (s / 60) % 60, sec = s % 60;
  auto unit = [](int64_t n, const char* one) { return std::to_string(n) + " " + one + (n == 1 ? "" : "s"); };
  if (h > 0) return m ? unit(h, "hour") + " " + unit(m, "minute") : unit(h, "hour");
  if (m > 0) return sec ? unit(m, "minute") + " " + unit(sec, "second") : unit(m, "minute");
  return unit(sec, "second");
}

std::string sizeWords(int64_t bytes) {
  if (bytes < 1000 * 1000) return format("%d KB", (int)std::max<int64_t>(1, (bytes + 999) / 1000));
  if (bytes < 1000LL * 1000 * 1000) return format("%.1f MB", bytes / 1e6);
  return format("%.2f GB", bytes / 1e9);
}

// Cut to at most max bytes, keeping whole UTF-8 characters, without a space or a dot at the end (Windows drops those).
static std::string capName(std::string name, size_t max) {
  if (name.size() > max) {
    size_t cut = max;
    while (cut > 0 && ((unsigned char)name[cut] & 0xC0) == 0x80) --cut;
    name = trim(name.substr(0, cut));
  }
  while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
  return name;
}

std::string recordingBaseName(const std::string& station, int64_t unixSec, size_t maxStation) {
  std::string name = capName(safeFileName(station.empty() ? std::string("Recording") : station), maxStation);
  if (name.empty()) name = "Recording";
  return name + " " + localTimeText(unixSec, "%Y-%m-%d %H.%M");
}

std::string songFileName(int number, const std::string& song) {
  std::string name = capName(safeFileName(song.empty() ? std::string("Recording") : song), 80);
  if (name.empty()) name = "Recording";
  return format("%02d ", number) + name;
}

void splitSongTitle(const std::string& song, std::string& artist, std::string& title) {
  size_t d = song.find(" - ");
  if (d == std::string::npos || d == 0 || d + 3 >= song.size()) {
    artist.clear();
    title = trim(song);
    return;
  }
  artist = trim(song.substr(0, d));
  title = trim(song.substr(d + 3));
}

namespace {

// ---------------------------------------------------------------------------------------------
// Little helpers

// Float -1..1 to 16-bit with TPDF dither (digital silence stays silent).
struct Dither {
  uint32_t seed = 0x2545F491u;
  float next() {
    seed = seed * 1664525u + 1013904223u;
    return (float)(seed >> 8) * (1.0f / 16777216.0f);
  }
  int32_t operator()(float x) {
    if (x == 0.0f) return 0;
    float v = x * 32767.0f + (next() - next());
    long q = std::lround(v);
    return (int32_t)std::max(-32768L, std::min(32767L, q));
  }
};

void put16le(std::string& s, uint32_t v) {
  s += (char)(v & 0xFF);
  s += (char)((v >> 8) & 0xFF);
}
void put32le(std::string& s, uint32_t v) {
  put16le(s, v & 0xFFFF);
  put16le(s, v >> 16);
}
void put16be(std::string& s, uint32_t v) {
  s += (char)((v >> 8) & 0xFF);
  s += (char)(v & 0xFF);
}
void put24be(std::string& s, uint32_t v) {
  s += (char)((v >> 16) & 0xFF);
  put16be(s, v & 0xFFFF);
}
void put32be(std::string& s, uint32_t v) {
  put16be(s, v >> 16);
  put16be(s, v & 0xFFFF);
}
void put64be(std::string& s, uint64_t v) {
  put32be(s, (uint32_t)(v >> 32));
  put32be(s, (uint32_t)v);
}

bool writeAll(FILE* f, const void* p, size_t n) { return n == 0 || fwrite(p, 1, n, f) == n; }
bool writeAll(FILE* f, const std::string& s) { return writeAll(f, s.data(), s.size()); }
const char* kDiskError = "the file couldn't be written (is the disk full?)";

// ---------------------------------------------------------------------------------------------
// WAV, 16-bit

class WavWriter : public PcmFileWriter {
 public:
  ~WavWriter() override {
    if (f_) fclose(f_);
  }
  const char* extension() const override { return ".wav"; }
  bool open(const std::string& path, int rate, int channels, std::string& err) override {
    f_ = openFile(path, "wb");
    if (!f_) {
      err = "the file couldn't be made";
      return false;
    }
    channels_ = channels;
    std::string h = "RIFF";
    put32le(h, 36);
    h += "WAVEfmt ";
    put32le(h, 16);
    put16le(h, 1);
    put16le(h, (uint32_t)channels);
    put32le(h, (uint32_t)rate);
    put32le(h, (uint32_t)(rate * channels * 2));
    put16le(h, (uint32_t)(channels * 2));
    put16le(h, 16);
    h += "data";
    put32le(h, 0);
    if (!writeAll(f_, h)) {
      err = kDiskError;
      return false;
    }
    return true;
  }
  bool write(const float* pcm, int frames, std::string& err) override {
    size_t n = (size_t)frames * (size_t)channels_;
    if (data_ + n * 2 > 0xFFFFFFFFULL - 64) {
      err = "a WAV file can't hold more than 4 GB (choose FLAC or AAC for long recordings)";
      return false;
    }
    buf_.resize(n);
    for (size_t i = 0; i < n; ++i) buf_[i] = (int16_t)dither_(pcm[i]);  // WAV is little-endian, as both platforms are
    if (!writeAll(f_, buf_.data(), n * 2)) {
      err = kDiskError;
      return false;
    }
    data_ += n * 2;
    return true;
  }
  bool close(std::string& err) override {
    if (!f_) return true;
    bool ok = true;
    if (data_ & 1) ok = writeAll(f_, "\0", 1);
    std::string riff, data;
    put32le(riff, (uint32_t)(36 + data_ + (data_ & 1)));
    put32le(data, (uint32_t)data_);
    ok = ok && seekFile(f_, 4) && writeAll(f_, riff) && seekFile(f_, 40) && writeAll(f_, data);
    ok = (fclose(f_) == 0) && ok;
    f_ = nullptr;
    if (!ok) err = kDiskError;
    return ok;
  }
  int64_t bytes() const override { return 44 + (int64_t)data_; }

 private:
  FILE* f_ = nullptr;
  int channels_ = 2;
  uint64_t data_ = 0;
  std::vector<int16_t> buf_;
  Dither dither_;
};

// ---------------------------------------------------------------------------------------------
// FLAC, 16-bit: fixed blocks of 4096 samples, each channel the best of a constant, a fixed predictor (orders 0-4)
// with Rice-coded residuals, or the samples themselves; stereo as left/right, left/side, side/right or mid/side,
// whichever is smallest. Plays in every FLAC player (checked against Apple's FLAC decoder).

class BitWriter {
 public:
  void put(uint32_t v, int n) {  // the low n bits of v, n = 0..32
    if (n <= 0) return;
    if (n < 32) v &= (1u << n) - 1;
    acc_ = (acc_ << n) | v;
    bits_ += n;
    while (bits_ >= 8) {
      bits_ -= 8;
      out_.push_back((uint8_t)(acc_ >> bits_));
    }
    acc_ &= (1ull << bits_) - 1;
  }
  void putUnary(uint32_t zeros) {  // that many 0 bits, then a 1
    while (zeros >= 31) {
      put(0, 31);
      zeros -= 31;
    }
    put(1, (int)zeros + 1);
  }
  void alignZero() {
    if (bits_) put(0, 8 - bits_);
  }
  const std::vector<uint8_t>& bytes() const { return out_; }
  void clear() {
    out_.clear();
    acc_ = 0;
    bits_ = 0;
  }

 private:
  std::vector<uint8_t> out_;
  uint64_t acc_ = 0;
  int bits_ = 0;
};

uint8_t crc8(const uint8_t* p, size_t n) {
  uint8_t c = 0;
  for (size_t i = 0; i < n; ++i) {
    c ^= p[i];
    for (int k = 0; k < 8; ++k) c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
  }
  return c;
}

uint16_t crc16(const uint8_t* p, size_t n) {
  static uint16_t table[256];
  static std::once_flag once;
  std::call_once(once, [] {
    for (int i = 0; i < 256; ++i) {
      uint16_t c = (uint16_t)(i << 8);
      for (int k = 0; k < 8; ++k) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x8005) : (uint16_t)(c << 1);
      table[i] = c;
    }
  });
  uint16_t c = 0;
  for (size_t i = 0; i < n; ++i) c = (uint16_t)((c << 8) ^ table[((c >> 8) ^ p[i]) & 0xFF]);
  return c;
}

inline uint32_t zigzag(int32_t r) { return ((uint32_t)r << 1) ^ (uint32_t)(r >> 31); }

class FlacWriter : public PcmFileWriter {
 public:
  FlacWriter(const std::string& title, const std::string& artist) : title_(title), artist_(artist) {}
  ~FlacWriter() override {
    if (f_) fclose(f_);
  }
  const char* extension() const override { return ".flac"; }

  bool open(const std::string& path, int rate, int channels, std::string& err) override {
    if (rate <= 0 || rate > 655350 || channels < 1 || channels > 2) {
      err = "this sample rate can't be saved as FLAC";
      return false;
    }
    rate_ = rate;
    channels_ = channels;
    switch (rate) {
      case 88200: rateCode_ = 1; break;
      case 176400: rateCode_ = 2; break;
      case 192000: rateCode_ = 3; break;
      case 8000: rateCode_ = 4; break;
      case 16000: rateCode_ = 5; break;
      case 22050: rateCode_ = 6; break;
      case 24000: rateCode_ = 7; break;
      case 32000: rateCode_ = 8; break;
      case 44100: rateCode_ = 9; break;
      case 48000: rateCode_ = 10; break;
      case 96000: rateCode_ = 11; break;
      default:  // in the frame header itself, as libFLAC does (decoders don't all look in STREAMINFO)
        if (rate % 1000 == 0 && rate <= 255000) rateCode_ = 12;      // kHz in 8 bits
        else if (rate % 10 == 0 && rate <= 655350) rateCode_ = 14;   // tens of Hz in 16 bits
        else if (rate <= 65535) rateCode_ = 13;                      // Hz in 16 bits
        else rateCode_ = 0;                                          // from STREAMINFO
        break;
    }
    f_ = openFile(path, "wb");
    if (!f_) {
      err = "the file couldn't be made";
      return false;
    }
    std::string h = "fLaC";
    h += (char)0x00;  // STREAMINFO, not the last block
    put24be(h, 34);
    h += streamInfo();
    std::string vc;
    std::string vendor = std::string(kAppName) + " " + kAppVersion;
    put32le(vc, (uint32_t)vendor.size());
    vc += vendor;
    std::vector<std::string> comments;
    if (!title_.empty()) comments.push_back("TITLE=" + title_);
    if (!artist_.empty()) comments.push_back("ARTIST=" + artist_);
    comments.push_back("DATE=" + isoDate(unixSeconds()));
    comments.push_back(std::string("COMMENT=Recorded with ") + kAppName);
    put32le(vc, (uint32_t)comments.size());
    for (auto& c : comments) {
      put32le(vc, (uint32_t)c.size());
      vc += c;
    }
    h += (char)0x84;  // VORBIS_COMMENT, the last block
    put24be(h, (uint32_t)vc.size());
    h += vc;
    if (!writeAll(f_, h)) {
      err = kDiskError;
      return false;
    }
    bytes_ = (int64_t)h.size();
    for (int c = 0; c < 2; ++c) pending_[c].reserve(kBlock);
    return true;
  }

  bool write(const float* pcm, int frames, std::string& err) override {
    for (int i = 0; i < frames; ++i) {
      for (int c = 0; c < channels_; ++c) pending_[c].push_back(dither_(pcm[(size_t)i * (size_t)channels_ + (size_t)c]));
      if ((int)pending_[0].size() == kBlock && !flushBlock(err)) return false;
    }
    return true;
  }

  bool close(std::string& err) override {
    if (!f_) return true;
    bool ok = pending_[0].empty() || flushBlock(err);
    std::string si = streamInfo();
    if (ok) ok = seekFile(f_, 8) && writeAll(f_, si);
    ok = (fclose(f_) == 0) && ok;
    f_ = nullptr;
    if (!ok && err.empty()) err = kDiskError;
    return ok;
  }
  int64_t bytes() const override { return bytes_; }

 private:
  static const int kBlock = 4096;

  std::string streamInfo() const {
    BitWriter b;
    b.put(kBlock, 16);
    b.put(kBlock, 16);
    b.put(minFrame_ == UINT32_MAX ? 0 : minFrame_, 24);
    b.put(maxFrame_, 24);
    b.put((uint32_t)rate_, 20);
    b.put((uint32_t)(channels_ - 1), 3);
    b.put(15, 5);  // 16 bits per sample
    b.put((uint32_t)((total_ >> 32) & 0xF), 4);
    b.put((uint32_t)(total_ & 0xFFFFFFFFu), 32);
    for (int i = 0; i < 16; ++i) b.put(0, 8);  // no MD5 signature
    return std::string(b.bytes().begin(), b.bytes().end());
  }

  // Sum of |residual| for each fixed predictor order, over the samples all orders share.
  static void fixedSums(const int32_t* x, int n, uint64_t sums[5]) {
    for (int k = 0; k < 5; ++k) sums[k] = 0;
    for (int i = 4; i < n; ++i) {
      int64_t e0 = x[i], e1 = e0 - x[i - 1], d1 = (int64_t)x[i - 1] - x[i - 2], e2 = e1 - d1;
      int64_t d2 = d1 - ((int64_t)x[i - 2] - x[i - 3]), e3 = e2 - d2;
      int64_t d3 = d2 - (((int64_t)x[i - 2] - x[i - 3]) - ((int64_t)x[i - 3] - x[i - 4])), e4 = e3 - d3;
      sums[0] += (uint64_t)std::llabs(e0);
      sums[1] += (uint64_t)std::llabs(e1);
      sums[2] += (uint64_t)std::llabs(e2);
      sums[3] += (uint64_t)std::llabs(e3);
      sums[4] += (uint64_t)std::llabs(e4);
    }
  }
  static uint64_t bestSum(const int32_t* x, int n) {
    if (n < 5) return 0;
    uint64_t s[5];
    fixedSums(x, n, s);
    return *std::min_element(s, s + 5);
  }

  void residuals(const int32_t* x, int n, int order) {
    res_.assign((size_t)n, 0);
    for (int i = order; i < n; ++i) {
      int64_t r;
      switch (order) {
        case 0: r = x[i]; break;
        case 1: r = (int64_t)x[i] - x[i - 1]; break;
        case 2: r = (int64_t)x[i] - 2LL * x[i - 1] + x[i - 2]; break;
        case 3: r = (int64_t)x[i] - 3LL * x[i - 1] + 3LL * x[i - 2] - x[i - 3]; break;
        default: r = (int64_t)x[i] - 4LL * x[i - 1] + 6LL * x[i - 2] - 4LL * x[i - 3] + x[i - 4]; break;
      }
      res_[(size_t)i] = (int32_t)r;
    }
  }

  struct Partition {
    int param = 0;   // Rice parameter, or -1 for raw (escaped) samples
    int rawBits = 0;
  };

  // Best coding of residuals [start, end): returns its size in bits (parameter field included).
  uint64_t codePartition(int start, int end, int paramBits, int maxParam, Partition& p) const {
    uint64_t sum = 0;
    int32_t lo = 0, hi = 0;
    for (int i = start; i < end; ++i) {
      sum += zigzag(res_[(size_t)i]);
      lo = std::min(lo, res_[(size_t)i]);
      hi = std::max(hi, res_[(size_t)i]);
    }
    int count = end - start;
    // raw: enough bits for the widest residual, two's complement
    auto bitlen = [](uint32_t v) {
      int b = 0;
      while (v) {
        ++b;
        v >>= 1;
      }
      return b;
    };
    int raw = 1 + std::max(bitlen((uint32_t)hi), bitlen((uint32_t)(-(int64_t)lo - 1)));
    uint64_t best = (uint64_t)paramBits + 5 + (uint64_t)count * (uint64_t)raw;
    p.param = -1;
    p.rawBits = raw;
    if (count == 0) {
      p.param = 0;
      return (uint64_t)paramBits;
    }
    int guess = 0;
    uint64_t mean = sum / (uint64_t)count;
    while (guess < maxParam && (mean >> (guess + 1)) > 0) ++guess;
    for (int k = std::max(0, guess - 1); k <= std::min(maxParam, guess + 1); ++k) {
      uint64_t bits = (uint64_t)paramBits + (uint64_t)count * (uint64_t)(k + 1);
      for (int i = start; i < end; ++i) bits += zigzag(res_[(size_t)i]) >> k;
      if (bits < best) {
        best = bits;
        p.param = k;
      }
    }
    return best;
  }

  // Residual section for a fixed predictor of `order`: chooses the partitioning and the Rice parameters.
  uint64_t planResidual(int n, int order, int& method, int& partOrder, std::vector<Partition>& parts) const {
    uint64_t bestBits = UINT64_MAX;
    for (int m = 0; m < 2; ++m) {
      int paramBits = m ? 5 : 4, maxParam = m ? 30 : 14;
      for (int po = 0; po <= 8; ++po) {
        if (po > 0 && (n % (1 << po) != 0 || (n >> po) <= order)) break;
        int size = n >> po;
        std::vector<Partition> ps((size_t)1 << po);
        uint64_t bits = 2 + 4;
        for (int j = 0; j < (1 << po); ++j) {
          int start = j == 0 ? order : j * size, end = (j + 1) * size;
          bits += codePartition(start, end, paramBits, maxParam, ps[(size_t)j]);
        }
        if (bits < bestBits) {
          bestBits = bits;
          method = m;
          partOrder = po;
          parts = ps;
        }
      }
    }
    return bestBits;
  }

  void subframe(BitWriter& bw, const int32_t* x, int n, int bps) {
    bool constant = true;
    for (int i = 1; i < n && constant; ++i) constant = x[i] == x[0];
    if (constant) {
      bw.put(0, 8);  // pad bit, type 000000 (constant), no wasted bits
      bw.put((uint32_t)x[0], bps);
      return;
    }
    int order = 0;
    if (n >= 5) {
      uint64_t s[5];
      fixedSums(x, n, s);
      order = (int)(std::min_element(s, s + 5) - s);
    }
    residuals(x, n, order);
    int method = 0, po = 0;
    std::vector<Partition> parts;
    uint64_t bits = 8 + (uint64_t)order * (uint64_t)bps + planResidual(n, order, method, po, parts);
    if (bits >= 8 + (uint64_t)n * (uint64_t)bps) {  // the samples themselves are smaller
      bw.put(0x02, 8);  // pad bit, type 000001 (verbatim), no wasted bits
      for (int i = 0; i < n; ++i) bw.put((uint32_t)x[i], bps);
      return;
    }
    bw.put((uint32_t)((0x08 | order) << 1), 8);  // pad bit, type 001ooo (fixed), no wasted bits
    for (int i = 0; i < order; ++i) bw.put((uint32_t)x[i], bps);
    bw.put((uint32_t)method, 2);
    bw.put((uint32_t)po, 4);
    int paramBits = method ? 5 : 4;
    uint32_t escape = method ? 31 : 15;
    int size = n >> po;
    for (int j = 0; j < (1 << po); ++j) {
      int start = j == 0 ? order : j * size, end = (j + 1) * size;
      const Partition& p = parts[(size_t)j];
      if (p.param < 0) {
        bw.put(escape, paramBits);
        bw.put((uint32_t)p.rawBits, 5);
        for (int i = start; i < end; ++i) bw.put((uint32_t)res_[(size_t)i], p.rawBits);
        continue;
      }
      bw.put((uint32_t)p.param, paramBits);
      for (int i = start; i < end; ++i) {
        uint32_t u = zigzag(res_[(size_t)i]);
        bw.putUnary(u >> p.param);
        bw.put(u, p.param);
      }
    }
  }

  void putUtf8(BitWriter& bw, uint64_t v) {
    if (v < 0x80) {
      bw.put((uint32_t)v, 8);
      return;
    }
    int bytes = v < 0x800 ? 2 : v < 0x10000 ? 3 : v < 0x200000 ? 4 : v < 0x4000000 ? 5 : v < 0x80000000ULL ? 6 : 7;
    if (bytes == 7) bw.put(0xFE, 8);
    else bw.put(((0xFF00u >> bytes) & 0xFF) | (uint32_t)(v >> ((bytes - 1) * 6)), 8);
    for (int i = bytes - 2; i >= 0; --i) bw.put(0x80 | (uint32_t)((v >> (i * 6)) & 0x3F), 8);
  }

  bool flushBlock(std::string& err) {
    int n = (int)pending_[0].size();
    if (n == 0) return true;
    const int32_t* L = pending_[0].data();
    const int32_t* R = channels_ == 2 ? pending_[1].data() : nullptr;
    int chanCode = 0;
    if (R) {
      mid_.resize((size_t)n);
      side_.resize((size_t)n);
      for (int i = 0; i < n; ++i) {
        mid_[(size_t)i] = (L[i] + R[i]) >> 1;
        side_[(size_t)i] = L[i] - R[i];
      }
      uint64_t l = bestSum(L, n), r = bestSum(R, n), m = bestSum(mid_.data(), n), s = bestSum(side_.data(), n);
      uint64_t options[4] = {l + r, l + s, s + r, m + s};
      int best = (int)(std::min_element(options, options + 4) - options);
      chanCode = best == 0 ? 1 : best == 1 ? 8 : best == 2 ? 9 : 10;
    }
    BitWriter& bw = frame_;
    bw.clear();
    bw.put(0xFFF8, 16);  // sync, fixed block size
    bool full = n == kBlock;
    bw.put(full ? 12u : 7u, 4);  // 4096, or the size in 16 bits after the frame number
    bw.put((uint32_t)rateCode_, 4);
    bw.put((uint32_t)chanCode, 4);
    bw.put(4, 3);  // 16 bits per sample
    bw.put(0, 1);
    putUtf8(bw, frameNumber_);
    if (!full) bw.put((uint32_t)(n - 1), 16);
    if (rateCode_ == 12) bw.put((uint32_t)(rate_ / 1000), 8);
    else if (rateCode_ == 13) bw.put((uint32_t)rate_, 16);
    else if (rateCode_ == 14) bw.put((uint32_t)(rate_ / 10), 16);
    bw.put(crc8(bw.bytes().data(), bw.bytes().size()), 8);
    switch (chanCode) {
      case 0: subframe(bw, L, n, 16); break;
      case 1:
        subframe(bw, L, n, 16);
        subframe(bw, R, n, 16);
        break;
      case 8:
        subframe(bw, L, n, 16);
        subframe(bw, side_.data(), n, 17);
        break;
      case 9:
        subframe(bw, side_.data(), n, 17);
        subframe(bw, R, n, 16);
        break;
      default:
        subframe(bw, mid_.data(), n, 16);
        subframe(bw, side_.data(), n, 17);
        break;
    }
    bw.alignZero();
    bw.put(crc16(bw.bytes().data(), bw.bytes().size()), 16);
    if (!writeAll(f_, bw.bytes().data(), bw.bytes().size())) {
      err = kDiskError;
      return false;
    }
    uint32_t size = (uint32_t)bw.bytes().size();
    minFrame_ = std::min(minFrame_, size);
    maxFrame_ = std::max(maxFrame_, size);
    bytes_ += size;
    total_ += (uint64_t)n;
    ++frameNumber_;
    for (int c = 0; c < 2; ++c) pending_[c].clear();
    return true;
  }

  std::string title_, artist_;
  FILE* f_ = nullptr;
  int rate_ = 48000, channels_ = 2, rateCode_ = 0;
  uint64_t total_ = 0, frameNumber_ = 0;
  uint32_t minFrame_ = UINT32_MAX, maxFrame_ = 0;
  int64_t bytes_ = 0;
  std::vector<int32_t> pending_[2], mid_, side_, res_;
  BitWriter frame_;
  Dither dither_;
};

// ---------------------------------------------------------------------------------------------
// AAC in an MPEG-4 audio file (.m4a): the platform encodes, this writes the file. The audio goes in one 'mdat'
// box as it comes; the index ('moov') is written when the recording ends.

std::string box(const char* type, const std::string& payload) {
  std::string s;
  put32be(s, (uint32_t)(8 + payload.size()));
  s.append(type, 4);
  return s + payload;
}
std::string fullBox(const char* type, uint8_t version, uint32_t flags, const std::string& payload) {
  std::string s;
  s += (char)version;
  put24be(s, flags);
  return box(type, s + payload);
}
std::string descriptor(uint8_t tag, const std::string& body) {
  std::string s;
  s += (char)tag;
  size_t n = body.size();  // the 4-byte length form, as Apple writes it
  s += (char)(0x80 | ((n >> 21) & 0x7F));
  s += (char)(0x80 | ((n >> 14) & 0x7F));
  s += (char)(0x80 | ((n >> 7) & 0x7F));
  s += (char)(n & 0x7F);
  return s + body;
}
std::string matrix() {
  std::string s;
  const uint32_t m[9] = {0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000};
  for (uint32_t v : m) put32be(s, v);
  return s;
}

class M4aWriter : public PcmFileWriter {
 public:
  M4aWriter(int kbps, const std::string& title, const std::string& artist) : kbps_(kbps), title_(title), artist_(artist) {}
  ~M4aWriter() override {
    if (f_) fclose(f_);
  }
  const char* extension() const override { return ".m4a"; }

  bool open(const std::string& path, int rate, int channels, std::string& err) override {
    enc_ = platformCreateAacEncoder();
    if (!enc_) {
      err = "this computer has no AAC encoder";
      return false;
    }
    channels_ = channels;
    encRate_ = rate == 44100 || rate == 48000 ? rate : 48000;
    if (encRate_ != rate) {
      if (channels != 2) {
        err = "this sample rate can't be saved as AAC";
        return false;
      }
      resample_ = true;
      rs_.setRates(rate, encRate_);
    }
    bool okRate = false;
    for (int k : kAacKbps) okRate = okRate || k == kbps_;
    if (!okRate) kbps_ = kDefaultAacKbps;
    if (!enc_->open(encRate_, channels, kbps_, err)) return false;
    f_ = openFile(path, "wb");
    if (!f_) {
      err = "the file couldn't be made";
      return false;
    }
    std::string ftyp;
    ftyp += "M4A ";
    put32be(ftyp, 0x200);
    ftyp += "M4A isomiso2mp42";
    std::string head = box("ftyp", ftyp);
    std::string mdat;
    put32be(mdat, 1);  // the size is in the 64 bits after the type
    mdat += "mdat";
    put64be(mdat, 16);
    mdatAt_ = (int64_t)head.size();
    head += mdat;
    if (!writeAll(f_, head)) {
      err = kDiskError;
      return false;
    }
    pos_ = (int64_t)head.size();
    created_ = (uint64_t)unixSeconds() + 2082844800ULL;  // seconds since 1904
    return true;
  }

  bool write(const float* pcm, int frames, std::string& err) override {
    if (resample_) {
      tmp_.clear();
      rs_.process(pcm, frames, tmp_);
      return encode(tmp_.data(), (int)(tmp_.size() / 2), err);
    }
    return encode(pcm, frames, err);
  }

  bool close(std::string& err) override {
    if (!f_) return true;
    bool ok = !writeError_;
    if (ok && enc_) ok = enc_->finish([this](const uint8_t* p, size_t n) { frame(p, n); }, err) && !writeError_;
    if (ok) {
      std::string size;
      put64be(size, (uint64_t)(pos_ - mdatAt_));
      std::string index = moov();
      ok = seekFile(f_, mdatAt_ + 8) && writeAll(f_, size) && seekFile(f_, pos_) && writeAll(f_, index);
      if (ok) pos_ += (int64_t)index.size();  // bytes() is now the whole file
    }
    ok = (fclose(f_) == 0) && ok;
    f_ = nullptr;
    if (!ok && err.empty()) err = kDiskError;
    return ok;
  }
  int64_t bytes() const override { return pos_; }

 private:
  static const int kPerChunk = 32;  // frames per chunk in the index

  bool encode(const float* pcm, int frames, std::string& err) {
    if (frames <= 0) return true;
    if (!enc_->encode(pcm, frames, [this](const uint8_t* p, size_t n) { frame(p, n); }, err)) return false;
    if (writeError_) err = kDiskError;
    return !writeError_;
  }

  void frame(const uint8_t* p, size_t n) {
    if (writeError_ || n == 0) return;
    if (!writeAll(f_, p, n)) {
      writeError_ = true;
      return;
    }
    if (sizes_.size() % kPerChunk == 0) chunks_.push_back((uint64_t)pos_);
    sizes_.push_back((uint32_t)n);
    maxSize_ = std::max(maxSize_, (uint32_t)n);
    pos_ += (int64_t)n;
  }

  std::string moov() const {
    uint64_t samples = (uint64_t)sizes_.size() * 1024;
    bool big = samples > 0xFFFFFFFFULL;
    auto times = [&](std::string& s, uint32_t timescale, bool withTimescale, uint32_t trackId) {
      if (big) {
        put64be(s, created_);
        put64be(s, created_);
      } else {
        put32be(s, (uint32_t)created_);
        put32be(s, (uint32_t)created_);
      }
      if (trackId) {
        put32be(s, trackId);
        put32be(s, 0);
      }
      if (withTimescale) put32be(s, timescale);
      if (big) put64be(s, samples);
      else put32be(s, (uint32_t)samples);
    };
    uint32_t rate = (uint32_t)encRate_;
    std::string mvhd;
    times(mvhd, rate, true, 0);
    put32be(mvhd, 0x00010000);  // rate 1.0
    put16be(mvhd, 0x0100);      // volume 1.0
    mvhd += std::string(10, '\0');
    mvhd += matrix();
    mvhd += std::string(24, '\0');
    put32be(mvhd, 2);  // next track id

    std::string tkhd;
    times(tkhd, 0, false, 1);
    tkhd += std::string(8, '\0');
    put16be(tkhd, 0);       // layer
    put16be(tkhd, 0);       // alternate group
    put16be(tkhd, 0x0100);  // volume
    put16be(tkhd, 0);
    tkhd += matrix();
    put32be(tkhd, 0);
    put32be(tkhd, 0);

    std::string mdhd;
    times(mdhd, rate, true, 0);
    put16be(mdhd, 0x55C4);  // language "und"
    put16be(mdhd, 0);

    std::string hdlr;
    put32be(hdlr, 0);
    hdlr += "soun";
    hdlr += std::string(12, '\0');
    hdlr += std::string("SoundHandler") + '\0';

    // the sample description: AAC-LC with its AudioSpecificConfig
    static const int rates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    int sfi = 3;
    for (int i = 0; i < 13; ++i)
      if (rates[i] == encRate_) sfi = i;
    uint16_t asc = (uint16_t)((2 << 11) | (sfi << 7) | (channels_ << 3));
    std::string ascBytes;
    put16be(ascBytes, asc);
    double seconds = samples ? (double)samples / rate : 0;
    uint64_t total = 0;
    for (uint32_t s : sizes_) total += s;
    uint32_t avg = seconds > 0 ? (uint32_t)(total * 8 / seconds) : (uint32_t)kbps_ * 1000;
    uint32_t peak = std::max(avg, (uint32_t)((uint64_t)maxSize_ * 8 * rate / 1024));
    std::string dcd;
    dcd += (char)0x40;  // MPEG-4 audio
    dcd += (char)0x15;  // audio stream
    put24be(dcd, std::max<uint32_t>(maxSize_, 768u * (uint32_t)channels_));
    put32be(dcd, peak);
    put32be(dcd, avg);
    dcd += descriptor(0x05, ascBytes);
    std::string es;
    put16be(es, 0);  // ES id
    es += (char)0;
    es += descriptor(0x04, dcd);
    es += descriptor(0x06, std::string(1, (char)0x02));
    std::string mp4a = std::string(6, '\0');
    put16be(mp4a, 1);  // data reference index
    mp4a += std::string(8, '\0');
    put16be(mp4a, (uint32_t)channels_);
    put16be(mp4a, 16);
    put16be(mp4a, 0);
    put16be(mp4a, 0);
    put32be(mp4a, rate << 16);
    mp4a += fullBox("esds", 0, 0, descriptor(0x03, es));
    std::string stsd;
    put32be(stsd, 1);
    stsd += box("mp4a", mp4a);

    std::string stts;
    if (sizes_.empty()) {
      put32be(stts, 0);
    } else {
      put32be(stts, 1);
      put32be(stts, (uint32_t)sizes_.size());
      put32be(stts, 1024);
    }
    std::string stsc;
    size_t nChunks = chunks_.size(), rest = sizes_.size() % kPerChunk;
    std::vector<std::pair<uint32_t, uint32_t>> runs;  // first chunk, frames per chunk
    if (nChunks) {
      if (rest == 0) runs.push_back({1, kPerChunk});
      else if (nChunks == 1) runs.push_back({1, (uint32_t)rest});
      else {
        runs.push_back({1, kPerChunk});
        runs.push_back({(uint32_t)nChunks, (uint32_t)rest});
      }
    }
    put32be(stsc, (uint32_t)runs.size());
    for (auto& r : runs) {
      put32be(stsc, r.first);
      put32be(stsc, r.second);
      put32be(stsc, 1);
    }
    std::string stsz;
    put32be(stsz, 0);
    put32be(stsz, (uint32_t)sizes_.size());
    for (uint32_t s : sizes_) put32be(stsz, s);
    bool co64 = !chunks_.empty() && chunks_.back() > 0xFFFFFFFFULL;
    std::string stco;
    put32be(stco, (uint32_t)chunks_.size());
    for (uint64_t o : chunks_) {
      if (co64) put64be(stco, o);
      else put32be(stco, (uint32_t)o);
    }
    std::string stbl = box("stsd", std::string(4, '\0') + stsd) + fullBox("stts", 0, 0, stts) +
                       fullBox("stsc", 0, 0, stsc) + fullBox("stsz", 0, 0, stsz) +
                       fullBox(co64 ? "co64" : "stco", 0, 0, stco);
    std::string dref;
    put32be(dref, 1);
    dref += fullBox("url ", 0, 1, "");
    std::string minf = fullBox("smhd", 0, 0, std::string(4, '\0')) + box("dinf", fullBox("dref", 0, 0, dref)) +
                       box("stbl", stbl);
    std::string mdia = fullBox("mdhd", big ? 1 : 0, 0, mdhd) + fullBox("hdlr", 0, 0, hdlr) + box("minf", minf);
    std::string trak = box("trak", fullBox("tkhd", big ? 1 : 0, 7, tkhd) + box("mdia", mdia));

    // tags: title, artist (the station), the app, the date
    std::string ilst;
    auto tag = [&](const char* type, const std::string& value) {
      if (value.empty()) return;
      std::string d;
      put32be(d, 1);  // UTF-8 text
      put32be(d, 0);
      ilst += box(type, box("data", d + value));
    };
    tag("\xA9nam", title_);
    tag("\xA9" "ART", artist_);
    tag("\xA9" "day", isoDate(unixSeconds()));
    tag("\xA9too", std::string(kAppName) + " " + kAppVersion);
    std::string mhdlr;
    put32be(mhdlr, 0);
    mhdlr += "mdirappl";
    mhdlr += std::string(9, '\0');
    std::string udta = box("udta", fullBox("meta", 0, 0, fullBox("hdlr", 0, 0, mhdlr) + box("ilst", ilst)));
    return box("moov", fullBox("mvhd", big ? 1 : 0, 0, mvhd) + trak + udta);
  }

  int kbps_;
  std::string title_, artist_;
  std::unique_ptr<AacEncoder> enc_;
  FILE* f_ = nullptr;
  int channels_ = 2, encRate_ = 48000;
  bool resample_ = false, writeError_ = false;
  Resampler rs_;
  std::vector<float> tmp_;
  int64_t mdatAt_ = 0, pos_ = 0;
  uint64_t created_ = 0;
  std::vector<uint32_t> sizes_;
  std::vector<uint64_t> chunks_;
  uint32_t maxSize_ = 0;
};

}  // namespace

std::unique_ptr<PcmFileWriter> makeWavWriter() { return std::unique_ptr<PcmFileWriter>(new WavWriter()); }
std::unique_ptr<PcmFileWriter> makeFlacWriter(const std::string& title, const std::string& artist) {
  return std::unique_ptr<PcmFileWriter>(new FlacWriter(title, artist));
}
std::unique_ptr<PcmFileWriter> makeM4aWriter(int kbps, const std::string& title, const std::string& artist) {
  return std::unique_ptr<PcmFileWriter>(new M4aWriter(kbps, title, artist));
}

// ---------------------------------------------------------------------------------------------
// Recording

namespace {
// Split by song: a song's file starts once its title has held this long (a jingle, or a title the station corrects
// a moment later, goes with the song after it), or once this much of it waited when titles keep changing.
constexpr double kSongSettleSeconds = 5;
constexpr double kSongHoldMostSeconds = 30;
// Started before the song's title is known (it comes a moment after the station's first sound, or is still waiting
// in the buffer): the first file waits this long for it, so it's named after the song, not a second of the station.
constexpr double kFirstSongWaitSeconds = 15;
}  // namespace

Recording::Recording(const RecordOptions& o, int outputRate) : opt_(o), rate_(outputRate > 0 ? outputRate : 48000) {
  if (opt_.what != RecordWhat::StreamAsSent) ring_.reset(new StereoRing((size_t)rate_ * 15));
  if (opt_.splitBySong) song_ = opt_.song;
}

Recording::~Recording() {
  finish();
  if (thread_.joinable()) thread_.join();
  if (raw_) fclose(raw_);
}

std::string Recording::fileTitle() const {
  if (!song_.empty()) return song_;
  return opt_.station.empty() ? std::string("Recording") : opt_.station;
}

bool Recording::uniquePath(const std::string& ext, std::string& path, std::string& err) {
  std::string base = opt_.splitBySong
                         ? pathJoin(dir_, songFileName(fileNo_, fileTitle()))
                         : pathJoin(opt_.folder, opt_.baseName.empty() ? std::string("Recording") : opt_.baseName);
  for (int i = 1; i < 1000; ++i) {
    path = base + (i == 1 ? std::string() : format(" (%d)", i)) + ext;
    if (!fileExists(path)) return true;
  }
  err = "there are too many recordings with this name";
  return false;
}

bool Recording::makeSongFolder(std::string& err) {
  std::string base = pathJoin(opt_.folder, opt_.baseName.empty() ? std::string("Recording") : opt_.baseName);
  for (int i = 1; i < 1000; ++i) {
    std::string d = base + (i == 1 ? std::string() : format(" (%d)", i));
    if (fileExists(d)) continue;
    if (!makeDirs(d)) break;
    dir_ = d;
    return true;
  }
  err = "the folder for the recording's songs couldn't be made";
  return false;
}

std::unique_ptr<PcmFileWriter> Recording::newPcmWriter() const {
  std::string title, artist = opt_.station;
  if (opt_.splitBySong) {
    std::string a;
    splitSongTitle(song_, a, title);
    if (!a.empty()) artist = a;
    if (title.empty()) title = fileTitle();
  } else {
    title = (opt_.station.empty() ? std::string("Recording") : opt_.station) + " " +
            localTimeText(unixSeconds(), "%Y-%m-%d %H:%M");
  }
  switch (opt_.format) {
    case RecordFormat::FLAC: return makeFlacWriter(title, artist);
    case RecordFormat::WAV: return makeWavWriter();
    default: return makeM4aWriter(opt_.aacKbps, title, artist);
  }
}

bool Recording::start(std::string& err) {
  if (opt_.folder.empty() || !makeDirs(opt_.folder)) {
    err = "the folder " + opt_.folder + " couldn't be made";
    return false;
  }
  if (opt_.splitBySong && !makeSongFolder(err)) return false;
  if (opt_.what != RecordWhat::StreamAsSent) {
    pcm_ = newPcmWriter();
    std::string path;
    if (!uniquePath(pcm_->extension(), path, err)) {
      pcm_.reset();
      if (!dir_.empty()) removeEmptyFolder(dir_);
      return false;
    }
    // The file and its encoder are made, used and closed on the writing thread (Windows' encoder wants one thread).
    std::promise<std::string> opened;
    std::future<std::string> result = opened.get_future();
    thread_ = std::thread([this, path](std::promise<std::string> p) {
      std::string e;
      if (pcm_->open(path, rate_, 2, e)) {
        fileOpened(path);
        p.set_value(std::string());
        run();
        return;
      }
      std::string ignored;
      pcm_->close(ignored);
      pcm_.reset();
      removeFile(path);
      done_.store(true);
      p.set_value(e.empty() ? std::string("the file couldn't be made") : e);
    }, std::move(opened));
    err = result.get();
    if (!err.empty()) {
      thread_.join();
      if (!dir_.empty()) removeEmptyFolder(dir_);
      return false;
    }
    return true;
  }
  thread_ = std::thread([this] { run(); });
  return true;
}

void Recording::pushPcm(const float* stereo, int frames) {
  if (!ring_ || frames <= 0 || finishing_.load(std::memory_order_relaxed)) return;
  size_t w = ring_->write(stereo, (size_t)frames);
  if (w > 0) handed_.fetch_add((int64_t)w, std::memory_order_relaxed);
  if (w < (size_t)frames) dropped_.fetch_add((int64_t)frames - (int64_t)w, std::memory_order_relaxed);
}

void Recording::pushBytes(const uint8_t* data, size_t n, Codec codec, double seconds) {
  if (ring_ || n == 0 || finishing_.load()) return;
  std::lock_guard<std::mutex> lk(m_);
  if (queued_ > (size_t)32 * 1024 * 1024) return;  // the disk stopped taking it: fail() says so
  if (piecesIn_.empty()) piecesIn_.emplace_back();
  Piece& p = piecesIn_.back();
  p.bytes.append((const char*)data, n);
  p.seconds += seconds;
  p.codec = codec;
  queued_ += n;
}

void Recording::songChange(const std::string& song, int64_t framesFromNow) {
  if (!opt_.splitBySong || !ring_ || song.empty() || finishing_.load()) return;
  int64_t at = handed_.load(std::memory_order_relaxed) + std::max<int64_t>(0, framesFromNow);
  std::lock_guard<std::mutex> lk(m_);
  if (!marks_.empty()) at = std::max(at, marks_.back().at);  // songs come in order
  marks_.push_back({at, song});
}

void Recording::songChangeBytes(const std::string& song) {
  if (!opt_.splitBySong || ring_ || song.empty() || finishing_.load()) return;
  std::lock_guard<std::mutex> lk(m_);
  piecesIn_.emplace_back();
  piecesIn_.back().newSong = true;
  piecesIn_.back().song = song;
}

void Recording::songChangesNow() {
  if (!opt_.splitBySong || !ring_) return;
  int64_t now = handed_.load(std::memory_order_relaxed);
  std::lock_guard<std::mutex> lk(m_);
  for (auto& mk : marks_) mk.at = std::min(mk.at, now);
}

void Recording::finish() { finishing_.store(true); }

void Recording::fail(const std::string& why) {
  std::lock_guard<std::mutex> lk(m_);
  if (error_.empty()) error_ = why;
  failed_.store(true);
}

void Recording::setSong(const std::string& song) {
  std::lock_guard<std::mutex> lk(m_);
  song_ = song;
}

void Recording::fileOpened(const std::string& path) {
  fileSeconds_ = 0;
  fileBytes_ = 0;
  std::lock_guard<std::mutex> lk(m_);
  path_ = path;
  files_ = savedFiles_ + 1;
}

void Recording::fileClosed(bool hadSound, int64_t fileBytes) {
  std::string path;
  {
    std::lock_guard<std::mutex> lk(m_);
    path = path_;
  }
  if (hadSound) {
    closedBytes_ += fileBytes;
    ++savedFiles_;
    lastSaved_ = path;
    ++fileNo_;
  } else {
    removeFile(path);  // no sound in it: no empty file is left behind, and the next file takes its number
  }
  fileSeconds_ = 0;
  fileBytes_ = 0;
  std::lock_guard<std::mutex> lk(m_);
  path_ = lastSaved_;
  files_ = savedFiles_;
  bytes_ = closedBytes_;
}

// ---- sound: what you hear, or the station's sound

void Recording::writeSound(std::vector<float>& buf) {
  for (;;) {
    for (;;) {  // songs that start where the writing has got to
      std::string song;
      {
        std::lock_guard<std::mutex> lk(m_);
        if (marks_.empty() || marks_.front().at > taken_) break;
        song = marks_.front().song;
        marks_.pop_front();
      }
      soundSongChange(song);
      if (failed_.load()) return;
    }
    int64_t want = 4096;
    {
      std::lock_guard<std::mutex> lk(m_);
      if (!marks_.empty()) want = std::min<int64_t>(want, marks_.front().at - taken_);
    }
    if (want <= 0) continue;  // a song came in just now that starts right here
    size_t n = ring_->read(buf.data(), (size_t)want);
    if (n == 0) return;
    taken_ += (int64_t)n;
    if (!writeSoundFrames(buf.data(), n)) return;
  }
}

void Recording::soundSongChange(const std::string& song) {
  if (holding_ && holdSong_.empty()) {  // the first title, waited for: it names the song the waiting file holds
    holdSong_ = song;
    endSoundHold();
    return;
  }
  if (holding_) {  // another title soon after: the waiting file takes the newer one
    holdSong_ = song;
    holdUntil_ = taken_ + (int64_t)(kSongSettleSeconds * rate_);
    setSong(song);
    return;
  }
  if (song == song_) return;  // the same song goes on (its title was sent again)
  closeSoundFile();
  if (failed_.load()) return;
  holding_ = true;
  holdSong_ = song;
  holdSound_.clear();
  holdUntil_ = taken_ + (int64_t)(kSongSettleSeconds * rate_);
  holdEnd_ = taken_ + (int64_t)(kSongHoldMostSeconds * rate_);
  setSong(song);
  std::lock_guard<std::mutex> lk(m_);
  files_ = savedFiles_ + 1;
}

bool Recording::writeSoundFrames(const float* p, size_t frames, bool counted) {
  double secs = (double)frames / rate_;
  if (holding_) {  // the length shown goes on while the file waits
    holdSound_.insert(holdSound_.end(), p, p + frames * 2);
    {
      std::lock_guard<std::mutex> lk(m_);
      seconds_ += secs;
    }
    if (taken_ >= holdUntil_ || taken_ >= holdEnd_) return endSoundHold();
    return true;
  }
  if (!pcm_ && !openSoundFile()) return false;
  std::string e;
  if (!pcm_->write(p, (int)frames, e)) {
    fail(e);
    return false;
  }
  fileSeconds_ += secs;
  std::lock_guard<std::mutex> lk(m_);
  if (!counted) seconds_ += secs;
  bytes_ = closedBytes_ + pcm_->bytes();
  return true;
}

bool Recording::endSoundHold() {
  holding_ = false;
  setSong(holdSong_);
  std::vector<float> held;
  held.swap(holdSound_);
  if (held.empty()) return true;
  return writeSoundFrames(held.data(), held.size() / 2, true);
}

bool Recording::openSoundFile() {
  pcm_ = newPcmWriter();
  std::string path, e;
  if (!uniquePath(pcm_->extension(), path, e)) {
    pcm_.reset();
    fail(e);
    return false;
  }
  if (!pcm_->open(path, rate_, 2, e)) {
    std::string ignored;
    pcm_->close(ignored);
    pcm_.reset();
    removeFile(path);
    fail(e.empty() ? std::string("the next song's file couldn't be made") : e);
    return false;
  }
  fileOpened(path);
  return true;
}

void Recording::closeSoundFile() {
  if (!pcm_) return;
  std::string e;
  bool ok = pcm_->close(e);
  int64_t b = pcm_->bytes();
  pcm_.reset();  // the encoder goes on the thread that used it
  bool hadSound = fileSeconds_ > 0;
  fileClosed(hadSound, b);
  if (!ok && hadSound) fail(e.empty() ? kDiskError : e);  // a file with no sound goes anyway
}

// ---- the station's stream, as sent

void Recording::writeStream() {
  std::deque<Piece> pieces;
  {
    std::lock_guard<std::mutex> lk(m_);
    pieces.swap(piecesIn_);
    queued_ = 0;
  }
  for (auto& pc : pieces) {
    if (pc.newSong) streamSongChange(pc.song);
    if (failed_.load()) return;
    if (!pc.bytes.empty() && !writeStreamBytes(pc.bytes, pc.seconds, pc.codec)) return;
  }
}

void Recording::streamSongChange(const std::string& song) {
  if (holding_ && holdSong_.empty()) {  // the first title, waited for: it names the song the waiting file holds
    holdSong_ = song;
    endStreamHold();
    return;
  }
  if (holding_) {  // another title soon after: the waiting file takes the newer one
    holdSong_ = song;
    sinceSong_ = 0;
    setSong(song);
    return;
  }
  if (song == song_) return;  // the same song goes on (its title was sent again)
  if (!raw_) {  // nothing written yet: the first file takes this song's name
    setSong(song);
    return;
  }
  closeStreamFile();
  if (failed_.load()) return;
  holding_ = true;
  holdSong_ = song;
  holdBytes_.clear();
  holdSeconds_ = sinceSong_ = 0;
  setSong(song);
  std::lock_guard<std::mutex> lk(m_);
  files_ = savedFiles_ + 1;
}

bool Recording::writeStreamBytes(const std::string& bytes, double seconds, Codec codec, bool counted) {
  if (holding_) {  // the length shown goes on while the file waits
    holdBytes_ += bytes;
    holdSeconds_ += seconds;
    sinceSong_ += seconds;
    holdCodec_ = codec;
    {
      std::lock_guard<std::mutex> lk(m_);
      seconds_ += seconds;
    }
    double settle = holdSong_.empty() ? kFirstSongWaitSeconds : kSongSettleSeconds;  // empty: waiting for a first title
    if (sinceSong_ >= settle || holdSeconds_ >= kSongHoldMostSeconds) return endStreamHold();
    return true;
  }
  std::string e;
  if (!raw_ && !openStreamFile(codec, e)) {
    fail(e);
    return false;
  }
  if (!writeAll(raw_, bytes)) {
    fail(kDiskError);
    return false;
  }
  fileSeconds_ += seconds;
  fileBytes_ += (int64_t)bytes.size();
  std::lock_guard<std::mutex> lk(m_);
  if (!counted) seconds_ += seconds;
  bytes_ = closedBytes_ + fileBytes_;
  return true;
}

bool Recording::endStreamHold() {
  holding_ = false;
  setSong(holdSong_);
  std::string held;
  held.swap(holdBytes_);
  double secs = holdSeconds_;
  holdSeconds_ = sinceSong_ = 0;
  if (held.empty()) return true;
  return writeStreamBytes(held, secs, holdCodec_, true);
}

bool Recording::openStreamFile(Codec codec, std::string& err) {
  std::string path;
  if (!uniquePath(codec == Codec::AAC ? ".aac" : (codec == Codec::Vorbis ? ".ogg" : ".mp3"), path, err)) return false;
  raw_ = openFile(path, "wb");
  if (!raw_) {
    err = "the file couldn't be made";
    return false;
  }
  fileOpened(path);
  return true;
}

void Recording::closeStreamFile() {
  if (!raw_) return;
  bool ok = fclose(raw_) == 0;
  raw_ = nullptr;
  fileClosed(fileSeconds_ > 0, fileBytes_);
  if (!ok) fail(kDiskError);
}

// ---- the writing thread

// Split by song, started before the song playing has a title: the first file waits for the station's first title,
// which names the song already playing, instead of starting as a second or two named after the station. With no
// title in time it's named after the station.
void Recording::waitForFirstSong() {
  if (ring_) closeSoundFile();  // made only to check that the file can be made: with no sound in it, it goes
  if (failed_.load()) return;
  holding_ = true;
  holdSong_.clear();
  holdSound_.clear();
  holdBytes_.clear();
  holdSeconds_ = sinceSong_ = 0;
  holdUntil_ = holdEnd_ = taken_ + (int64_t)(kFirstSongWaitSeconds * rate_);
  std::lock_guard<std::mutex> lk(m_);
  files_ = savedFiles_ + 1;
}

void Recording::run() {
  if (opt_.splitBySong && song_.empty()) waitForFirstSong();
  std::vector<float> buf(4096 * 2);
  for (;;) {
    bool last = finishing_.load();
    if (!failed_.load()) {
      if (ring_) writeSound(buf);
      else writeStream();
    }
    if (last || failed_.load()) break;
    sleepMs(50);
  }
  // the end: a song's start still waiting goes in its file, and the last file is finished
  if (holding_ && !failed_.load()) {
    if (ring_) endSoundHold();
    else endStreamHold();
  }
  holding_ = false;
  if (ring_) closeSoundFile();
  else closeStreamFile();
  {
    std::lock_guard<std::mutex> lk(m_);
    if (savedFiles_ == 0 && error_.empty()) error_ = "no sound came from the station while recording";
  }
  if (!dir_.empty() && savedFiles_ == 0) removeEmptyFolder(dir_);
  int64_t lost = dropped_.load();
  if (lost > rate_ / 2) logf("recording: %.1f s of audio were skipped (the disk was slow)", (double)lost / rate_);
  done_.store(true);
}

RecordingStatus Recording::status() const {
  RecordingStatus st;
  std::lock_guard<std::mutex> lk(m_);
  st.active = !finishing_.load() && !failed_.load();
  st.finished = done_.load();
  st.path = path_;
  st.folder = dir_;
  st.files = files_;
  st.song = opt_.splitBySong ? song_ : std::string();
  st.seconds = seconds_;
  st.bytes = bytes_;
  st.error = error_;
  st.options = opt_;
  return st;
}

}  // namespace wd
