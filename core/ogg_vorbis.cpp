// Ogg Vorbis decoding: see ogg_vorbis.h.
#include "ogg_vorbis.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstring>
#include <functional>
#include <vector>

#include "common.h"
#include "frames.h"
#include "platform.h"

namespace wd {
namespace {

constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------- Ogg pages and packets

const uint32_t* crcTable() {
  static uint32_t table[256];
  static const bool ready = [] {
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t r = i << 24;
      for (int k = 0; k < 8; ++k) r = (r & 0x80000000u) ? (r << 1) ^ 0x04c11db7u : (r << 1);
      table[i] = r;
    }
    return true;
  }();
  (void)ready;
  return table;
}

uint32_t crcUpdate(uint32_t crc, const uint8_t* p, size_t n) {
  const uint32_t* t = crcTable();
  for (size_t i = 0; i < n; ++i) crc = (crc << 8) ^ t[((crc >> 24) ^ p[i]) & 0xffu];
  return crc;
}

uint32_t le32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

struct OggPage {
  const uint8_t* data = nullptr;  // the whole page
  size_t size = 0;
  uint8_t flags = 0;              // 1: goes on with the last page's packet, 2: a stream's first page, 4: its last
  int64_t granule = 0;
  uint32_t serial = 0;
  int segments = 0;
  const uint8_t* lacing = nullptr;
  const uint8_t* body = nullptr;
  size_t bodySize = 0;
};

// 1: a whole page at p (pg filled in), 0: more bytes are needed to tell, -1: no page here.
int parsePage(const uint8_t* p, size_t n, OggPage& pg) {
  static const uint8_t kCapture[4] = {'O', 'g', 'g', 'S'};
  if (memcmp(p, kCapture, std::min<size_t>(n, 4)) != 0) return -1;
  if (n < 27) return 0;
  if (p[4] != 0) return -1;  // version 0 is the only one
  int segs = p[26];
  if (n < 27 + (size_t)segs) return 0;
  size_t body = 0;
  for (int i = 0; i < segs; ++i) body += p[27 + i];
  size_t total = 27 + (size_t)segs + body;
  if (n < total) return 0;
  static const uint8_t kZero[4] = {0, 0, 0, 0};
  uint32_t crc = crcUpdate(0, p, 22);
  crc = crcUpdate(crc, kZero, 4);  // the CRC is taken with its own field zero
  crc = crcUpdate(crc, p + 26, total - 26);
  if (crc != le32(p + 22)) return -1;
  pg.data = p;
  pg.size = total;
  pg.flags = p[5];
  uint64_t g = 0;
  for (int i = 7; i >= 0; --i) g = (g << 8) | p[6 + i];
  pg.granule = (int64_t)g;
  pg.serial = le32(p + 14);
  pg.segments = segs;
  pg.lacing = p + 27;
  pg.body = p + 27 + segs;
  pg.bodySize = body;
  return 1;
}

// Finds the pages in bytes that come in any chunking; whatever lies between pages is skipped.
class PageReader {
 public:
  void feed(const uint8_t* p, size_t n, const std::function<void(const OggPage&)>& onPage) {
    buf_.insert(buf_.end(), p, p + n);
    size_t pos = 0;
    while (pos + 4 <= buf_.size()) {
      const uint8_t* b = buf_.data();
      if (b[pos] != 'O' || b[pos + 1] != 'g' || b[pos + 2] != 'g' || b[pos + 3] != 'S') {
        ++pos;
        continue;
      }
      OggPage pg;
      int r = parsePage(b + pos, buf_.size() - pos, pg);
      if (r == 0) break;
      if (r < 0) {
        ++pos;
        continue;
      }
      onPage(pg);
      pos += pg.size;
    }
    buf_.erase(buf_.begin(), buf_.begin() + (std::ptrdiff_t)pos);
    if (buf_.size() > (size_t)1 << 20) buf_.clear();  // no page in a megabyte: not Ogg any more
  }
  void reset() { buf_.clear(); }

 private:
  std::vector<uint8_t> buf_;
};

// The packets of one logical stream, put back together across pages.
class PacketAssembler {
 public:
  void page(const OggPage& pg, const std::function<void(const uint8_t*, size_t)>& onPacket) {
    bool skip = false;
    if (pg.flags & 1) {
      if (!open_) skip = true;  // the rest of a packet whose start never came
    } else {
      packet_.clear();
      open_ = false;
    }
    size_t off = 0;
    for (int i = 0; i < pg.segments; ++i) {
      size_t len = pg.lacing[i];
      if (!skip) {
        if (packet_.size() + len > kMaxPacket) {  // far bigger than any real packet
          skip = true;
          packet_.clear();
        } else {
          packet_.insert(packet_.end(), pg.body + off, pg.body + off + len);
        }
      }
      off += len;
      if (len < 255) {  // the packet ends here
        if (!skip) onPacket(packet_.data(), packet_.size());
        packet_.clear();
        skip = false;
        open_ = false;
      } else {
        open_ = !skip;  // it goes on, perhaps into the next page
      }
    }
  }
  void reset() {
    packet_.clear();
    open_ = false;
  }

 private:
  static constexpr size_t kMaxPacket = (size_t)4 << 20;
  std::vector<uint8_t> packet_;
  bool open_ = false;
};

bool isVorbisHeader(const uint8_t* p, size_t n, int type) {
  return n >= 7 && p[0] == type && memcmp(p + 1, "vorbis", 6) == 0;
}

// The comment header's song title: "Artist - Title", the title alone, or "".
bool readComment(const uint8_t* p, size_t n, std::string& title) {
  title.clear();
  if (!isVorbisHeader(p, n, 3)) return false;
  size_t pos = 7;
  auto u32 = [&](uint32_t& v) {
    if (pos + 4 > n) return false;
    v = le32(p + pos);
    pos += 4;
    return true;
  };
  uint32_t vendor = 0, count = 0;
  if (!u32(vendor) || vendor > n - pos) return true;
  pos += vendor;
  if (!u32(count)) return true;
  std::string artist, name;
  for (uint32_t i = 0; i < count && i < 4096; ++i) {
    uint32_t len = 0;
    if (!u32(len) || len > n - pos) break;
    std::string c((const char*)p + pos, len);
    pos += len;
    size_t eq = c.find('=');
    if (eq == std::string::npos) continue;
    std::string key = toLower(c.substr(0, eq)), val = cleanText(c.substr(eq + 1));
    if (key == "title" && name.empty()) name = val;
    else if (key == "artist" && artist.empty()) artist = val;
  }
  title = artist.empty() ? name : (name.empty() ? artist : artist + " - " + name);
  if (!validUtf8(title)) title = latin1ToUtf8(title);
  return true;
}

// ---------------------------------------------------------------- reading bits (least significant first)

class Bits {
 public:
  Bits(const uint8_t* p, size_t n) : p_(p), n_(n) {}
  uint32_t get(int bits) {  // up to 32; past the end of the packet: 0, and eop() is true from then on
    uint32_t v = 0;
    int got = 0;
    while (got < bits) {
      if (byte_ >= n_) {
        eop_ = true;
        return 0;
      }
      int take = std::min(8 - bit_, bits - got);
      uint32_t chunk = ((uint32_t)p_[byte_] >> bit_) & ((1u << take) - 1u);
      v |= chunk << got;
      got += take;
      bit_ += take;
      if (bit_ == 8) {
        bit_ = 0;
        ++byte_;
      }
    }
    return v;
  }
  bool eop() const { return eop_; }

 private:
  const uint8_t* p_;
  size_t n_;
  size_t byte_ = 0;
  int bit_ = 0;
  bool eop_ = false;
};

int ilog(uint32_t v) {
  int n = 0;
  while (v) {
    ++n;
    v >>= 1;
  }
  return n;
}

float float32Unpack(uint32_t x) {
  double mantissa = (double)(x & 0x1fffffu);
  if (x & 0x80000000u) mantissa = -mantissa;
  int exponent = (int)((x & 0x7fe00000u) >> 21);
  return (float)std::ldexp(mantissa, exponent - 788);
}

// The greatest r with r^dims <= entries.
int lookup1Values(int entries, int dims) {
  if (dims <= 0 || entries <= 0) return 0;
  auto fits = [&](long long base) {
    long long p = 1;
    for (int i = 0; i < dims; ++i) {
      p *= base;
      if (p > entries) return false;
    }
    return true;
  };
  int r = (int)std::floor(std::pow((double)entries, 1.0 / dims));
  while (r > 0 && !fits(r)) --r;
  while (fits((long long)r + 1)) ++r;
  return r;
}

// ---------------------------------------------------------------- codebooks

struct Codebook {
  int dims = 0;
  int entries = 0;
  std::vector<int32_t> tree;  // node i is tree[2i] (bit 0) and tree[2i + 1]: > 0 a node, < 0 entry -(e + 1), 0 none
  int single = -1;            // a codebook with one entry: its codeword's bits are read, and it's always that one
  int singleLen = 0;
  int lookupType = 0;
  std::vector<float> vq;  // entries × dims values (codebooks with a lookup)

  int decode(Bits& b) const {
    if (single >= 0) {
      b.get(singleLen);
      return b.eop() ? -1 : single;
    }
    if (tree.empty()) return -1;
    int node = 0;
    for (;;) {
      uint32_t bit = b.get(1);
      if (b.eop()) return -1;
      int32_t next = tree[(size_t)node * 2 + bit];
      if (next < 0) return -next - 1;
      if (next == 0) return -1;  // no such codeword: the packet is damaged
      node = next;
    }
  }
  const float* vector(int entry) const { return &vq[(size_t)entry * (size_t)dims]; }
};

// Codewords in entry order, each the lowest free one of its length (the specification's rule, as libvorbis
// assigns them), put in a tree read most significant bit first.
bool buildTree(const std::vector<uint8_t>& len, std::vector<int32_t>& tree) {
  uint32_t marker[33] = {0};
  tree.assign(2, 0);
  size_t maxNodes = len.size() + 64;  // a whole code has one node fewer than it has codewords
  for (size_t i = 0; i < len.size(); ++i) {
    int l = len[i];
    if (!l) continue;
    uint32_t entry = marker[l];
    if (l < 32 && (entry >> l)) return false;  // more codewords than fit
    int node = 0;
    for (int k = l - 1; k >= 0; --k) {
      size_t slot = (size_t)node * 2 + ((entry >> k) & 1u);
      if (k == 0) {
        if (tree[slot] != 0) return false;
        tree[slot] = -(int32_t)i - 1;
      } else {
        if (tree[slot] < 0) return false;
        if (tree[slot] == 0) {
          if (tree.size() / 2 >= maxNodes) return false;
          tree[slot] = (int32_t)(tree.size() / 2);
          tree.push_back(0);
          tree.push_back(0);
        }
        node = tree[slot];
      }
    }
    for (int j = l; j > 0; --j) {  // the next free codeword of each length
      if (marker[j] & 1) {
        if (j == 1) marker[1]++;
        else marker[j] = marker[j - 1] << 1;
        break;
      }
      marker[j]++;
    }
    for (int j = l + 1; j < 33; ++j) {
      if ((marker[j] >> 1) == entry) {
        entry = marker[j];
        marker[j] = marker[j - 1] << 1;
      } else {
        break;
      }
    }
  }
  return true;
}

bool readCodebook(Bits& b, Codebook& cb, std::string& err) {
  err = "a codebook in the stream's setup is damaged";
  if (b.get(24) != 0x564342) return false;
  cb.dims = (int)b.get(16);
  cb.entries = (int)b.get(24);
  if (b.eop() || cb.dims <= 0 || cb.entries <= 0 || cb.entries > (1 << 20)) return false;
  std::vector<uint8_t> len((size_t)cb.entries, 0);
  if (!b.get(1)) {  // lengths one by one, perhaps with unused entries
    bool sparse = b.get(1) != 0;
    for (int i = 0; i < cb.entries; ++i) {
      if (sparse && !b.get(1)) continue;
      len[(size_t)i] = (uint8_t)(b.get(5) + 1);
    }
  } else {  // in order of length
    int cur = 0, curLen = (int)b.get(5) + 1;
    while (cur < cb.entries) {
      int num = (int)b.get(ilog((uint32_t)(cb.entries - cur)));
      if (b.eop() || num > cb.entries - cur || curLen > 32) return false;
      for (int i = 0; i < num; ++i) len[(size_t)(cur + i)] = (uint8_t)curLen;
      cur += num;
      ++curLen;
    }
  }
  if (b.eop()) return false;
  int used = 0, last = -1;
  for (int i = 0; i < cb.entries; ++i)
    if (len[(size_t)i]) {
      ++used;
      last = i;
    }
  if (used == 1) {
    cb.single = last;
    cb.singleLen = len[(size_t)last];
  } else if (used > 1 && !buildTree(len, cb.tree)) {
    return false;
  }
  cb.lookupType = (int)b.get(4);
  if (cb.lookupType == 1 || cb.lookupType == 2) {
    float minimum = float32Unpack(b.get(32)), delta = float32Unpack(b.get(32));
    int valueBits = (int)b.get(4) + 1;
    bool sequence = b.get(1) != 0;
    long long total = (long long)cb.entries * cb.dims;
    long long values = cb.lookupType == 1 ? lookup1Values(cb.entries, cb.dims) : total;
    if (values <= 0 || values > (1 << 22) || total > (1 << 22)) {
      err = "a codebook in the stream's setup is too big";
      return false;
    }
    std::vector<uint32_t> mult((size_t)values);
    for (auto& m : mult) m = b.get(valueBits);
    if (b.eop()) return false;
    cb.vq.assign((size_t)total, 0.f);
    for (int e = 0; e < cb.entries; ++e) {
      float lastValue = 0;
      float* v = &cb.vq[(size_t)e * (size_t)cb.dims];
      if (cb.lookupType == 1) {
        long long divisor = 1;
        for (int i = 0; i < cb.dims; ++i) {
          long long off = (e / divisor) % values;
          v[i] = (float)mult[(size_t)off] * delta + minimum + lastValue;
          if (sequence) lastValue = v[i];
          if (divisor <= cb.entries) divisor *= values;
        }
      } else {
        size_t off = (size_t)e * (size_t)cb.dims;
        for (int i = 0; i < cb.dims; ++i) {
          v[i] = (float)mult[off + (size_t)i] * delta + minimum + lastValue;
          if (sequence) lastValue = v[i];
        }
      }
    }
  } else if (cb.lookupType != 0) {
    return false;
  }
  err.clear();
  return true;
}

// ---------------------------------------------------------------- floors (type 1)

const float* inverseDbTable() {  // floor1_inverse_dB_table: 140 dB in 256 steps, 1.0649863e-07 .. 1
  static float table[256];
  static const bool ready = [] {
    double step = -std::log(1.0649863e-07) / 255.0;
    for (int i = 0; i < 256; ++i) table[i] = (float)std::exp((i - 255) * step);
    return true;
  }();
  (void)ready;
  return table;
}

struct Floor1 {
  std::vector<int> partClass;
  int classDim[16] = {0};
  int classSub[16] = {0};
  int classMaster[16] = {0};
  int subBooks[16][8];
  int multiplier = 1;
  std::vector<int> xs;
  std::vector<int> order;  // indexes into xs, smallest x first
  std::vector<int> lowNeighbour, highNeighbour;
};

bool readFloor1(Bits& b, Floor1& f, int books, std::string& err) {
  err = "a floor in the stream's setup is damaged";
  for (auto& row : f.subBooks)
    for (int& x : row) x = -1;
  int partitions = (int)b.get(5);
  int maxClass = -1;
  f.partClass.resize((size_t)partitions);
  for (int i = 0; i < partitions; ++i) {
    f.partClass[(size_t)i] = (int)b.get(4);
    maxClass = std::max(maxClass, f.partClass[(size_t)i]);
  }
  for (int c = 0; c <= maxClass; ++c) {
    f.classDim[c] = (int)b.get(3) + 1;
    f.classSub[c] = (int)b.get(2);
    if (f.classSub[c]) {
      f.classMaster[c] = (int)b.get(8);
      if (f.classMaster[c] >= books) return false;
    }
    for (int j = 0; j < (1 << f.classSub[c]); ++j) {
      f.subBooks[c][j] = (int)b.get(8) - 1;
      if (f.subBooks[c][j] >= books) return false;
    }
  }
  f.multiplier = (int)b.get(2) + 1;
  int rangeBits = (int)b.get(4);
  f.xs = {0, 1 << rangeBits};
  for (int i = 0; i < partitions; ++i) {
    int c = f.partClass[(size_t)i];
    for (int j = 0; j < f.classDim[c]; ++j) f.xs.push_back((int)b.get(rangeBits));
  }
  if (b.eop() || f.xs.size() > 65) return false;
  size_t n = f.xs.size();
  f.order.resize(n);
  for (size_t i = 0; i < n; ++i) f.order[i] = (int)i;
  std::sort(f.order.begin(), f.order.end(), [&](int a, int c) { return f.xs[(size_t)a] < f.xs[(size_t)c]; });
  for (size_t i = 1; i < n; ++i)
    if (f.xs[(size_t)f.order[i]] == f.xs[(size_t)f.order[i - 1]]) return false;  // each x once
  f.lowNeighbour.assign(n, 0);
  f.highNeighbour.assign(n, 1);
  for (size_t i = 2; i < n; ++i) {
    int lo = -1, hi = -1;
    for (size_t k = 0; k < i; ++k) {
      int x = f.xs[k];
      if (x < f.xs[i] && (lo < 0 || x > f.xs[(size_t)lo])) lo = (int)k;
      if (x > f.xs[i] && (hi < 0 || x < f.xs[(size_t)hi])) hi = (int)k;
    }
    if (lo < 0 || hi < 0) return false;
    f.lowNeighbour[i] = lo;
    f.highNeighbour[i] = hi;
  }
  err.clear();
  return true;
}

const int kFloorRange[4] = {256, 128, 86, 64};

// One channel's floor from the packet. false: the floor is unused (the channel is silent this time).
bool decodeFloor1(Bits& b, const Floor1& f, const std::vector<Codebook>& books, std::vector<int>& ys) {
  if (!b.get(1)) return false;
  int range = kFloorRange[f.multiplier - 1];
  int rb = ilog((uint32_t)(range - 1));
  ys.assign(f.xs.size(), 0);
  ys[0] = (int)b.get(rb);
  ys[1] = (int)b.get(rb);
  size_t off = 2;
  for (int cls : f.partClass) {
    int cdim = f.classDim[cls], cbits = f.classSub[cls], csub = (1 << cbits) - 1;
    int cval = 0;
    if (cbits) {
      cval = books[(size_t)f.classMaster[cls]].decode(b);
      if (cval < 0) return false;
    }
    for (int j = 0; j < cdim; ++j) {
      int book = f.subBooks[cls][cval & csub];
      cval >>= cbits;
      if (book >= 0) {
        int v = books[(size_t)book].decode(b);
        if (v < 0) return false;
        ys[off + (size_t)j] = v;
      }
    }
    off += (size_t)cdim;
  }
  return !b.eop();
}

int renderPoint(int x0, int y0, int x1, int y1, int x) {
  int dy = y1 - y0, adx = x1 - x0, ady = std::abs(dy);
  if (adx <= 0) return y0;
  int off = ady * (x - x0) / adx;
  return dy < 0 ? y0 - off : y0 + off;
}

void renderLine(int x0, int y0, int x1, int y1, int* v, int n) {
  int dy = y1 - y0, adx = x1 - x0, ady = std::abs(dy);
  if (adx <= 0) return;
  int base = dy / adx;
  int sy = dy < 0 ? base - 1 : base + 1;
  ady -= std::abs(base) * adx;
  int y = y0, err = 0;
  if (x0 >= 0 && x0 < n) v[x0] = y;
  for (int x = x0 + 1; x < x1; ++x) {
    err += ady;
    if (err >= adx) {
      err -= adx;
      y += sy;
    } else {
      y += base;
    }
    if (x >= 0 && x < n) v[x] = y;
  }
}

// The floor's curve over the n spectral lines, multiplied into spec.
void applyFloor1(const Floor1& f, const std::vector<int>& ys, int n, float* spec, std::vector<int>& line) {
  int range = kFloorRange[f.multiplier - 1];
  size_t count = f.xs.size();
  int finalY[65];
  bool step2[65];
  finalY[0] = ys[0];
  finalY[1] = ys[1];
  step2[0] = step2[1] = true;
  for (size_t i = 2; i < count; ++i) {
    int lo = f.lowNeighbour[i], hi = f.highNeighbour[i];
    int predicted = renderPoint(f.xs[(size_t)lo], finalY[lo], f.xs[(size_t)hi], finalY[hi], f.xs[i]);
    int val = ys[i];
    int highroom = range - predicted, lowroom = predicted;
    int room = (highroom < lowroom ? highroom : lowroom) * 2;
    step2[i] = false;
    if (val) {
      step2[lo] = step2[hi] = step2[i] = true;
      if (val >= room)
        finalY[i] = highroom > lowroom ? val - lowroom + predicted : predicted - val + highroom - 1;
      else
        finalY[i] = (val & 1) ? predicted - (val + 1) / 2 : predicted + val / 2;
    } else {
      finalY[i] = predicted;
    }
    finalY[i] = std::max(0, std::min(range - 1, finalY[i]));  // (a whole stream's values are always in range)
  }
  line.assign((size_t)n, 0);
  int lx = 0, ly = finalY[f.order[0]] * f.multiplier, hx = 0, hy = 0;
  for (size_t k = 1; k < count; ++k) {
    int i = f.order[k];
    if (!step2[i]) continue;
    hy = finalY[i] * f.multiplier;
    hx = f.xs[(size_t)i];
    renderLine(lx, ly, hx, hy, line.data(), n);
    lx = hx;
    ly = hy;
  }
  if (hx < n) renderLine(hx, hy, n, hy, line.data(), n);
  const float* db = inverseDbTable();
  for (int x = 0; x < n; ++x) spec[x] *= db[std::max(0, std::min(255, line[(size_t)x]))];
}

// ---------------------------------------------------------------- residues

struct Residue {
  int type = 0;
  int begin = 0, end = 0, partSize = 1, classifications = 1, classbook = 0;
  std::vector<std::array<int, 8>> books;  // per classification, the book of each pass (-1: none)
};

bool readResidue(Bits& b, Residue& r, int type, const std::vector<Codebook>& books, std::string& err) {
  err = "a residue in the stream's setup is damaged";
  r.type = type;
  r.begin = (int)b.get(24);
  r.end = (int)b.get(24);
  r.partSize = (int)b.get(24) + 1;
  r.classifications = (int)b.get(6) + 1;
  r.classbook = (int)b.get(8);
  if (b.eop() || r.classbook >= (int)books.size()) return false;
  std::vector<int> cascade((size_t)r.classifications);
  for (auto& c : cascade) {
    int low = (int)b.get(3);
    int high = b.get(1) ? (int)b.get(5) : 0;
    c = high * 8 + low;
  }
  r.books.resize((size_t)r.classifications);
  for (int i = 0; i < r.classifications; ++i)
    for (int j = 0; j < 8; ++j) {
      int book = -1;
      if ((cascade[(size_t)i] >> j) & 1) {
        book = (int)b.get(8);
        if (book >= (int)books.size() || books[(size_t)book].vq.empty()) return false;
        if (type == 0 && r.partSize % books[(size_t)book].dims) return false;
      }
      r.books[(size_t)i][(size_t)j] = book;
    }
  if (b.eop() || books[(size_t)r.classbook].dims <= 0) return false;
  err.clear();
  return true;
}

// Decodes a residue's partitions into the vectors (added to), for the vectors not marked not to be decoded.
// format1: residue 1 (and 2, on one interleaved vector); otherwise residue 0.
void decodePartitions(Bits& b, const Residue& r, const std::vector<Codebook>& books, float* const* vec,
                      const char* dnd, int ch, int actualSize, bool format1, std::vector<int>& cls) {
  int begin = std::min(r.begin, actualSize), end = std::min(r.end, actualSize);
  if (end <= begin) return;
  const Codebook& classbook = books[(size_t)r.classbook];
  int perWord = classbook.dims;
  int parts = (end - begin) / r.partSize;
  if (parts <= 0) return;
  size_t stride = (size_t)parts + (size_t)perWord;
  cls.assign(stride * (size_t)ch, 0);
  for (int pass = 0; pass < 8; ++pass) {
    int pc = 0;
    while (pc < parts) {
      if (pass == 0) {
        for (int j = 0; j < ch; ++j) {
          if (dnd[j]) continue;
          int temp = classbook.decode(b);
          if (temp < 0) return;  // the packet ended: the rest stays zero
          for (int i = perWord - 1; i >= 0; --i) {
            cls[(size_t)j * stride + (size_t)(i + pc)] = temp % r.classifications;
            temp /= r.classifications;
          }
        }
      }
      for (int i = 0; i < perWord && pc < parts; ++i, ++pc) {
        for (int j = 0; j < ch; ++j) {
          if (dnd[j]) continue;
          int book = r.books[(size_t)cls[(size_t)j * stride + (size_t)pc]][(size_t)pass];
          if (book < 0) continue;
          const Codebook& vb = books[(size_t)book];
          float* out = vec[j] + begin + pc * r.partSize;
          if (!format1) {
            int step = r.partSize / vb.dims;
            for (int k = 0; k < step; ++k) {
              int e = vb.decode(b);
              if (e < 0) return;
              const float* t = vb.vector(e);
              for (int d = 0; d < vb.dims; ++d) out[k + d * step] += t[d];
            }
          } else {
            int k = 0;
            while (k < r.partSize) {
              int e = vb.decode(b);
              if (e < 0) return;
              const float* t = vb.vector(e);
              for (int d = 0; d < vb.dims && k < r.partSize; ++d) out[k++] += t[d];
            }
          }
        }
      }
    }
  }
}

// ---------------------------------------------------------------- mappings, modes

struct Mapping {
  int submaps = 1;
  std::vector<int> magnitude, angle;  // coupling steps
  std::vector<int> mux;               // each channel's submap
  std::vector<int> submapFloor, submapResidue;
};

struct Mode {
  bool blockflag = false;
  int mapping = 0;
};

// ---------------------------------------------------------------- the inverse MDCT

class Fft {  // complex, radix 2, forward (e^-i)
 public:
  void init(int n) {
    n_ = n;
    rev_.assign((size_t)n, 0);
    int bits = ilog((uint32_t)n) - 1;
    for (int i = 0; i < n; ++i) {
      int r = 0;
      for (int k = 0; k < bits; ++k)
        if (i & (1 << k)) r |= 1 << (bits - 1 - k);
      rev_[(size_t)i] = r;
    }
    tw_.resize((size_t)std::max(1, n / 2));
    for (int k = 0; k < n / 2; ++k) tw_[(size_t)k] = std::polar(1.0f, (float)(-2.0 * kPi * k / n));
  }
  void run(std::complex<float>* a) const {
    for (int i = 0; i < n_; ++i)
      if (i < rev_[(size_t)i]) std::swap(a[i], a[rev_[(size_t)i]]);
    for (int len = 2; len <= n_; len <<= 1) {
      int half = len / 2, step = n_ / len;
      for (int i = 0; i < n_; i += len)
        for (int j = 0; j < half; ++j) {
          std::complex<float> t = a[i + j + half] * tw_[(size_t)(j * step)];
          a[i + j + half] = a[i + j] - t;
          a[i + j] += t;
        }
    }
  }

 private:
  int n_ = 0;
  std::vector<int> rev_;
  std::vector<std::complex<float>> tw_;
};

// y[n] = sum over k of X[k] cos(2 pi / N (n + 1/2 + N/4)(k + 1/2)), n < N, from the N/2 coefficients X: a DCT-IV
// of N/2 points by an N/4-point complex FFT, unfolded into the N outputs.
class Imdct {
 public:
  void init(int n) {
    n_ = n;
    int m = n / 2, l = n / 4;
    fft_.init(l);
    pre_.resize((size_t)l);
    post_.resize((size_t)l);
    for (int k = 0; k < l; ++k) {
      pre_[(size_t)k] = std::polar(1.0f, (float)(-kPi * k / m));
      post_[(size_t)k] = std::polar(1.0f, (float)(-kPi * (k + 0.25) / m));
    }
    buf_.resize((size_t)l);
    u_.resize((size_t)m);
  }
  void run(const float* x, float* y) {
    int m = n_ / 2, l = n_ / 4, h = m / 2;
    for (int k = 0; k < l; ++k) buf_[(size_t)k] = std::complex<float>(x[2 * k], x[m - 1 - 2 * k]) * pre_[(size_t)k];
    fft_.run(buf_.data());
    for (int j = 0; j < l; ++j) {
      std::complex<float> z = buf_[(size_t)j] * post_[(size_t)j];
      u_[(size_t)(2 * j)] = z.real();
      u_[(size_t)(m - 1 - 2 * j)] = -z.imag();
    }
    for (int i = 0; i < h; ++i) y[i] = u_[(size_t)(i + h)];
    for (int i = h; i < 3 * h; ++i) y[i] = -u_[(size_t)(3 * h - 1 - i)];
    for (int i = 3 * h; i < n_; ++i) y[i] = -u_[(size_t)(i - 3 * h)];
  }

 private:
  int n_ = 0;
  Fft fft_;
  std::vector<std::complex<float>> pre_, post_, buf_;
  std::vector<float> u_;
};

// ---------------------------------------------------------------- one logical Vorbis stream

class VorbisStream {
 public:
  bool identification(const uint8_t* p, size_t n, std::string& err) {
    err = "the stream's first Vorbis header is damaged";
    if (n < 30 || !isVorbisHeader(p, n, 1)) return false;
    Bits b(p + 7, n - 7);
    uint32_t version = b.get(32);
    channels_ = (int)b.get(8);
    rate_ = (int)b.get(32);
    b.get(32);
    b.get(32);
    b.get(32);
    int e0 = (int)b.get(4), e1 = (int)b.get(4);
    bool framing = b.get(1) != 0;
    if (b.eop() || version != 0 || channels_ <= 0 || rate_ <= 0 || rate_ > 384000 || e0 < 6 || e1 > 13 || e0 > e1 ||
        !framing)
      return false;
    bs_[0] = 1 << e0;
    bs_[1] = 1 << e1;
    err.clear();
    return true;
  }

  bool setup(const uint8_t* p, size_t n, std::string& err) {
    if (!isVorbisHeader(p, n, 5)) {
      err = "the stream's Vorbis setup header is missing";
      return false;
    }
    Bits b(p + 7, n - 7);
    books_.resize((size_t)b.get(8) + 1);
    size_t vqTotal = 0;
    for (auto& cb : books_) {
      if (!readCodebook(b, cb, err)) return false;
      vqTotal += cb.vq.size();
      if (vqTotal > ((size_t)1 << 23)) {  // far more than any real stream: a damaged setup
        err = "the stream's codebooks are too big";
        return false;
      }
    }
    int times = (int)b.get(6) + 1;
    for (int i = 0; i < times; ++i)
      if (b.get(16) != 0) {
        err = "the stream's setup is damaged";
        return false;
      }
    floors_.resize((size_t)b.get(6) + 1);
    for (auto& f : floors_) {
      int type = (int)b.get(16);
      if (type == 0) {
        unsupported_ = true;
        err = "This Ogg Vorbis stream uses an old kind of floor (type 0) that Berry Burst Radio can't decode";
        return false;
      }
      if (type != 1 || !readFloor1(b, f, (int)books_.size(), err)) {
        if (err.empty()) err = "the stream's setup is damaged";
        return false;
      }
    }
    residues_.resize((size_t)b.get(6) + 1);
    for (auto& r : residues_) {
      int type = (int)b.get(16);
      if (type > 2 || !readResidue(b, r, type, books_, err)) {
        if (err.empty()) err = "the stream's setup is damaged";
        return false;
      }
    }
    mappings_.resize((size_t)b.get(6) + 1);
    for (auto& m : mappings_)
      if (!readMapping(b, m, err)) return false;
    modes_.resize((size_t)b.get(6) + 1);
    for (auto& md : modes_) {
      md.blockflag = b.get(1) != 0;
      uint32_t window = b.get(16), transform = b.get(16);
      md.mapping = (int)b.get(8);
      if (window != 0 || transform != 0 || md.mapping >= (int)mappings_.size()) {
        err = "the stream's setup is damaged";
        return false;
      }
    }
    if (!b.get(1) || b.eop()) {
      err = "the stream's setup is damaged";
      return false;
    }
    modeBits_ = ilog((uint32_t)(modes_.size() - 1));
    for (int i = 0; i < 2; ++i) {
      imdct_[i].init(bs_[i]);
      int len = bs_[i] / 2;
      slope_[i].resize((size_t)len);
      for (int t = 0; t < len; ++t) {
        double s = std::sin((t + 0.5) / len * kPi / 2);
        slope_[i][(size_t)t] = (float)std::sin(kPi / 2 * s * s);
      }
    }
    size_t ch = (size_t)channels_;
    spec_.assign(ch, std::vector<float>((size_t)bs_[1] / 2));
    block_.assign(ch, std::vector<float>((size_t)bs_[1]));
    prev_.assign(ch, std::vector<float>((size_t)bs_[1]));
    mix_.assign(ch, std::vector<float>((size_t)bs_[1]));
    floorY_.assign(ch, std::vector<int>());
    floorUsed_.assign(ch, 0);
    noResidue_.assign(ch, 0);
    havePrev_ = false;
    err.clear();
    return true;
  }

  // Decodes an audio packet; returns how many frames it adds to out (interleaved, outChannels() wide).
  int audio(const uint8_t* p, size_t n, std::vector<float>& out) {
    if (n == 0 || modes_.empty()) return 0;
    Bits b(p, n);
    if (b.get(1) != 0) return 0;  // not an audio packet
    int mode = (int)b.get(modeBits_);
    if (b.eop() || mode >= (int)modes_.size()) return 0;
    const Mode& md = modes_[(size_t)mode];
    int big = md.blockflag ? 1 : 0;
    int N = bs_[big], half = N / 2;
    bool prevLong = false, nextLong = false;
    if (md.blockflag) {
      prevLong = b.get(1) != 0;
      nextLong = b.get(1) != 0;
      if (b.eop()) return 0;
    }
    const Mapping& mp = mappings_[(size_t)md.mapping];
    // floors, and which channels have anything
    for (int c = 0; c < channels_; ++c) {
      const Floor1& f = floors_[(size_t)mp.submapFloor[(size_t)mp.mux[(size_t)c]]];
      floorUsed_[(size_t)c] = decodeFloor1(b, f, books_, floorY_[(size_t)c]) ? 1 : 0;
      noResidue_[(size_t)c] = floorUsed_[(size_t)c] ? 0 : 1;
    }
    for (size_t i = 0; i < mp.magnitude.size(); ++i) {
      size_t m = (size_t)mp.magnitude[i], a = (size_t)mp.angle[i];
      if (!noResidue_[m] || !noResidue_[a]) noResidue_[m] = noResidue_[a] = 0;
    }
    // residues
    for (int c = 0; c < channels_; ++c) std::fill(spec_[(size_t)c].begin(), spec_[(size_t)c].begin() + half, 0.f);
    for (int s = 0; s < mp.submaps; ++s) {
      vecs_.clear();
      dnd_.clear();
      for (int c = 0; c < channels_; ++c)
        if (mp.mux[(size_t)c] == s) {
          vecs_.push_back(spec_[(size_t)c].data());
          dnd_.push_back(noResidue_[(size_t)c]);
        }
      if (vecs_.empty()) continue;
      const Residue& r = residues_[(size_t)mp.submapResidue[(size_t)s]];
      if (r.type == 2) {
        bool any = false;
        for (char d : dnd_)
          if (!d) any = true;
        if (!any) continue;
        int chn = (int)vecs_.size();
        inter_.assign((size_t)half * (size_t)chn, 0.f);
        float* iv = inter_.data();
        const char decodeIt = 0;
        decodePartitions(b, r, books_, &iv, &decodeIt, 1, half * chn, true, cls_);
        for (int i = 0; i < half; ++i)
          for (int c = 0; c < chn; ++c) vecs_[(size_t)c][i] = inter_[(size_t)i * (size_t)chn + (size_t)c];
      } else {
        decodePartitions(b, r, books_, vecs_.data(), dnd_.data(), (int)vecs_.size(), half, r.type == 1, cls_);
      }
    }
    // inverse coupling, last step first
    for (size_t i = mp.magnitude.size(); i-- > 0;) {
      float* mv = spec_[(size_t)mp.magnitude[i]].data();
      float* av = spec_[(size_t)mp.angle[i]].data();
      for (int j = 0; j < half; ++j) {
        float M = mv[j], A = av[j], nm, na;
        if (M > 0) {
          if (A > 0) {
            nm = M;
            na = M - A;
          } else {
            na = M;
            nm = M + A;
          }
        } else {
          if (A > 0) {
            nm = M;
            na = M + A;
          } else {
            na = M;
            nm = M - A;
          }
        }
        mv[j] = nm;
        av[j] = na;
      }
    }
    // floor curve times residue, then the inverse MDCT
    for (int c = 0; c < channels_; ++c) {
      float* x = spec_[(size_t)c].data();
      if (floorUsed_[(size_t)c]) {
        const Floor1& f = floors_[(size_t)mp.submapFloor[(size_t)mp.mux[(size_t)c]]];
        applyFloor1(f, floorY_[(size_t)c], half, x, line_);
      } else {
        std::fill(x, x + half, 0.f);
      }
      imdct_[big].run(x, block_[(size_t)c].data());
    }
    // the window: slopes as long as the overlap with the neighbouring block, short or long
    int center = N / 2, ls = 0, le = center, rs = center, re = N;
    if (md.blockflag && !prevLong) {
      ls = N / 4 - bs_[0] / 4;
      le = N / 4 + bs_[0] / 4;
    }
    if (md.blockflag && !nextLong) {
      rs = 3 * N / 4 - bs_[0] / 4;
      re = 3 * N / 4 + bs_[0] / 4;
    }
    const float* lslope = slope_[(le - ls) == bs_[1] / 2 ? 1 : 0].data();
    const float* rslope = slope_[(re - rs) == bs_[1] / 2 ? 1 : 0].data();
    int rlen = re - rs;
    for (int c = 0; c < channels_; ++c) {
      float* y = block_[(size_t)c].data();
      for (int i = 0; i < ls; ++i) y[i] = 0;
      for (int i = ls; i < le; ++i) y[i] *= lslope[i - ls];
      for (int i = rs; i < re; ++i) y[i] *= rslope[rlen - 1 - (i - rs)];
      for (int i = re; i < N; ++i) y[i] = 0;
    }
    // overlap-add: from the last block's centre to this one's
    int frames = 0;
    if (havePrev_) {
      int a = std::max(0, prevRs_ - prevCenter_);
      int ol = std::max(0, std::min(prevRe_ - prevRs_, le - ls));
      int after = std::max(0, center - le);
      frames = a + ol + after;
      for (int c = 0; c < channels_; ++c) {
        float* o = mix_[(size_t)c].data();
        const float* pv = prev_[(size_t)c].data();
        const float* y = block_[(size_t)c].data();
        int k = 0;
        for (int i = prevCenter_; i < prevCenter_ + a; ++i) o[k++] = pv[i];
        for (int t = 0; t < ol; ++t) o[k++] = pv[prevRs_ + t] + y[ls + t];
        for (int i = le; i < le + after; ++i) o[k++] = y[i];
      }
      writeFrames(frames, out);
    }
    for (int c = 0; c < channels_; ++c) std::swap(block_[(size_t)c], prev_[(size_t)c]);
    prevCenter_ = center;
    prevRs_ = rs;
    prevRe_ = re;
    havePrev_ = true;
    return frames;
  }

  void restart() { havePrev_ = false; }  // a break in the stream: start the overlap over
  int rate() const { return rate_; }
  int outChannels() const { return channels_ == 1 ? 1 : 2; }
  bool unsupported() const { return unsupported_; }

 private:
  bool readMapping(Bits& b, Mapping& m, std::string& err) {
    err = "a mapping in the stream's setup is damaged";
    if (b.get(16) != 0) return false;
    m.submaps = b.get(1) ? (int)b.get(4) + 1 : 1;
    if (b.get(1)) {
      int steps = (int)b.get(8) + 1;
      int bits = ilog((uint32_t)(channels_ - 1));
      for (int i = 0; i < steps; ++i) {
        int mg = (int)b.get(bits), an = (int)b.get(bits);
        if (mg == an || mg >= channels_ || an >= channels_) return false;
        m.magnitude.push_back(mg);
        m.angle.push_back(an);
      }
    }
    if (b.get(2) != 0) return false;
    m.mux.assign((size_t)channels_, 0);
    if (m.submaps > 1)
      for (auto& x : m.mux) {
        x = (int)b.get(4);
        if (x >= m.submaps) return false;
      }
    for (int i = 0; i < m.submaps; ++i) {
      b.get(8);  // unused
      int fl = (int)b.get(8), re = (int)b.get(8);
      if (fl >= (int)floors_.size() || re >= (int)residues_.size()) return false;
      m.submapFloor.push_back(fl);
      m.submapResidue.push_back(re);
    }
    if (b.eop()) return false;
    err.clear();
    return true;
  }

  void writeFrames(int frames, std::vector<float>& out) {
    int oc = outChannels();
    size_t base = out.size();
    out.resize(base + (size_t)frames * (size_t)oc);
    float* o = out.data() + base;
    auto clamp = [](float v) { return v > 1.f ? 1.f : (v < -1.f ? -1.f : v); };
    if (channels_ == 1) {
      const float* m = mix_[0].data();
      for (int i = 0; i < frames; ++i) o[i] = clamp(m[i]);
      return;
    }
    if (channels_ == 2) {
      const float* l = mix_[0].data();
      const float* r = mix_[1].data();
      for (int i = 0; i < frames; ++i) {
        o[2 * i] = clamp(l[i]);
        o[2 * i + 1] = clamp(r[i]);
      }
      return;
    }
    // More channels (Vorbis order: front left, centre, front right, then the surround ones, LFE last) mixed to two.
    static const float kL = 1.f, kC = 0.7071f, kS = 0.7071f;
    std::vector<std::pair<float, float>> g((size_t)channels_, {0.f, 0.f});
    switch (channels_) {
      case 3: g = {{kL, 0}, {kC, kC}, {0, kL}}; break;
      case 4: g = {{kL, 0}, {0, kL}, {kS, 0}, {0, kS}}; break;
      case 5: g = {{kL, 0}, {kC, kC}, {0, kL}, {kS, 0}, {0, kS}}; break;
      case 6: g = {{kL, 0}, {kC, kC}, {0, kL}, {kS, 0}, {0, kS}, {0, 0}}; break;
      case 7: g = {{kL, 0}, {kC, kC}, {0, kL}, {kS, 0}, {0, kS}, {0.5f, 0.5f}, {0, 0}}; break;
      case 8: g = {{kL, 0}, {kC, kC}, {0, kL}, {kS, 0}, {0, kS}, {kS, 0}, {0, kS}, {0, 0}}; break;
      default:
        for (int c = 0; c < channels_; ++c) g[(size_t)c] = {0.5f, 0.5f};
        break;
    }
    float sl = 0, sr = 0;
    for (auto& x : g) {
      sl += x.first;
      sr += x.second;
    }
    float norm = 1.f / std::max(1.f, std::max(sl, sr));
    for (int i = 0; i < frames; ++i) {
      float l = 0, r = 0;
      for (int c = 0; c < channels_; ++c) {
        l += mix_[(size_t)c][(size_t)i] * g[(size_t)c].first;
        r += mix_[(size_t)c][(size_t)i] * g[(size_t)c].second;
      }
      o[2 * i] = clamp(l * norm);
      o[2 * i + 1] = clamp(r * norm);
    }
  }

  int channels_ = 0, rate_ = 0;
  int bs_[2] = {256, 2048};
  bool unsupported_ = false;
  std::vector<Codebook> books_;
  std::vector<Floor1> floors_;
  std::vector<Residue> residues_;
  std::vector<Mapping> mappings_;
  std::vector<Mode> modes_;
  int modeBits_ = 0;
  Imdct imdct_[2];
  std::vector<float> slope_[2];
  std::vector<std::vector<float>> spec_, block_, prev_, mix_;
  std::vector<std::vector<int>> floorY_;
  std::vector<char> floorUsed_, noResidue_, dnd_;
  std::vector<float*> vecs_;
  std::vector<float> inter_;
  std::vector<int> cls_, line_;
  bool havePrev_ = false;
  int prevCenter_ = 0, prevRs_ = 0, prevRe_ = 0;
};

// ---------------------------------------------------------------- the decoder

class VorbisDecoder : public Decoder {
 public:
  bool open(Codec codec, std::string& err) override {
    if (codec != Codec::Vorbis) {
      err = "this decoder plays Ogg Vorbis only";
      return false;
    }
    return true;
  }
  bool feed(const uint8_t* data, size_t len, const std::function<void(const PcmBlock&)>& out,
            std::string& err) override {
    reader_.feed(data, len, [&](const OggPage& pg) { page(pg, out); });
    if (!fatal_.empty()) {
      err = fatal_;
      return false;
    }
    return true;
  }
  void reset() override {
    reader_.reset();
    packets_.reset();
    if (stream_) stream_->restart();
  }
  std::string formatName() const override { return "Ogg Vorbis"; }

 private:
  void page(const OggPage& pg, const std::function<void(const PcmBlock&)>& out) {
    if ((pg.flags & 2) && isVorbisHeader(pg.body, pg.bodySize, 1)) {  // a Vorbis stream begins (or the next song)
      serial_ = pg.serial;
      following_ = true;
      headers_ = 0;
      stream_.reset(new VorbisStream());
      packets_.reset();
    }
    if (!following_ || pg.serial != serial_) return;
    packets_.page(pg, [&](const uint8_t* p, size_t n) { packet(p, n, out); });
  }
  void packet(const uint8_t* p, size_t n, const std::function<void(const PcmBlock&)>& out) {
    if (!stream_ || n == 0) return;
    if (headers_ < 3) {
      std::string e, title;
      bool ok = headers_ == 0 ? stream_->identification(p, n, e)
                : headers_ == 1 ? (readComment(p, n, title) || (e = "the stream's comment header is missing", false))
                                : stream_->setup(p, n, e);
      if (!ok) {
        logf("ogg vorbis: header %d: %s", headers_ + 1, e.c_str());
        following_ = false;
        if (stream_->unsupported()) fatal_ = e;
        return;
      }
      ++headers_;
      return;
    }
    pcm_.clear();
    int frames = stream_->audio(p, n, pcm_);
    if (frames <= 0) return;
    PcmBlock b;
    b.data = pcm_.data();
    b.frames = frames;
    b.channels = stream_->outChannels();
    b.sampleRate = stream_->rate();
    out(b);
  }

  PageReader reader_;
  PacketAssembler packets_;
  std::unique_ptr<VorbisStream> stream_;
  uint32_t serial_ = 0;
  bool following_ = false;
  int headers_ = 0;
  std::vector<float> pcm_;
  std::string fatal_;
};

}  // namespace

std::string oggCodecName(const uint8_t* p, size_t n) {
  size_t pos = 0;
  bool anyPage = false, sawFirst = false;
  std::string found;
  while (pos + 27 <= n) {
    OggPage pg;
    if (parsePage(p + pos, n - pos, pg) != 1) {
      if (anyPage) break;
      ++pos;  // not at a page yet
      continue;
    }
    anyPage = true;
    pos += pg.size;
    if (!(pg.flags & 2)) {
      if (sawFirst) break;  // past the streams' first pages
      continue;             // joined in the middle of a stream: look for the next one to begin
    }
    sawFirst = true;
    const uint8_t* b = pg.body;
    size_t m = pg.bodySize;
    std::string name;
    if (isVorbisHeader(b, m, 1)) return "vorbis";
    if (m >= 8 && memcmp(b, "OpusHead", 8) == 0) name = "opus";
    else if (m >= 5 && b[0] == 0x7f && memcmp(b + 1, "FLAC", 4) == 0) name = "flac";
    else if (m >= 8 && memcmp(b, "Speex   ", 8) == 0) name = "speex";
    else if (m >= 7 && b[0] == 0x80 && memcmp(b + 1, "theora", 6) == 0) name = "theora";
    if (found.empty()) found = name;  // a skeleton's or a video's first page: the sound's may come next
  }
  if (!found.empty()) return found;
  return anyPage ? "other" : "";
}

std::unique_ptr<Decoder> createVorbisDecoder() { return std::unique_ptr<Decoder>(new VorbisDecoder()); }

std::unique_ptr<Decoder> createDecoder(Codec codec) {
  if (codec == Codec::Vorbis) return createVorbisDecoder();
  return platformCreateDecoder();
}

const char* codecLabel(Codec codec) {
  switch (codec) {
    case Codec::MP3: return "MP3";
    case Codec::AAC: return "AAC";
    case Codec::Vorbis: return "OGG";
    default: return "";
  }
}

// ---------------------------------------------------------------- watching a stream go by

// The header pages of the Vorbis stream going by: a stream's first page starts them, and they go on until its
// three header packets are complete.
struct HeaderTracker {
  PacketAssembler packets;
  uint32_t serial = 0;
  bool following = false;
  int headers = 0;
  std::string pages;

  // true when the page is one of the stream's header pages (and was added to them)
  bool page(const OggPage& pg, const std::function<void(int, const uint8_t*, size_t)>& onHeader) {
    if ((pg.flags & 2) && isVorbisHeader(pg.body, pg.bodySize, 1)) {
      serial = pg.serial;
      following = true;
      headers = 0;
      pages.clear();
      packets.reset();
    }
    if (!following || pg.serial != serial || headers >= 3) return false;
    pages.append((const char*)pg.data, pg.size);
    packets.page(pg, [&](const uint8_t* q, size_t m) {
      if (headers >= 3) return;
      if (onHeader) onHeader(headers, q, m);
      ++headers;
    });
    return true;
  }
};

struct OggWatcher::Impl {
  PageReader reader;
  HeaderTracker tracker;
  std::string title;
  bool titleNew = false;
};

OggWatcher::OggWatcher() : d_(new Impl) {}
OggWatcher::~OggWatcher() {}

void OggWatcher::feed(const uint8_t* p, size_t n) {
  Impl& d = *d_;
  d.reader.feed(p, n, [&](const OggPage& pg) {
    d.tracker.page(pg, [&](int index, const uint8_t* q, size_t m) {
      std::string t;
      if (index == 1 && readComment(q, m, t) && !t.empty() && t != d.title) {
        d.title = t;
        d.titleNew = true;
      }
    });
  });
}

bool OggWatcher::takeTitle(std::string& title) {
  if (!d_->titleNew) return false;
  d_->titleNew = false;
  title = d_->title;
  return true;
}

// ---------------------------------------------------------------- a recording of the stream as sent

struct OggRecordFilter::Impl {
  PageReader reader;
  HeaderTracker tracker;
  bool starting = false;  // a file has begun, and nothing is in it yet
  bool waiting = false;   // the file waits for a stream to begin (no headers were known)
  int next = 0;           // split by song: 1 a new file starts with the next stream to begin, 2 with the next page
};

OggRecordFilter::OggRecordFilter() : d_(new Impl) {}
OggRecordFilter::~OggRecordFilter() {}

void OggRecordFilter::beginFile() {
  d_->starting = true;
  d_->waiting = false;
}

void OggRecordFilter::beginNextFile(bool atNextStream) { d_->next = atNextStream ? 1 : 2; }
void OggRecordFilter::cancelNextFile() { d_->next = 0; }

void OggRecordFilter::gap() { d_->reader.reset(); }

void OggRecordFilter::feed(const uint8_t* p, size_t n, std::string* out, size_t* nextFileStart) {
  Impl& d = *d_;
  if (nextFileStart) *nextFileStart = std::string::npos;
  d.reader.feed(p, n, [&](const OggPage& pg) {
    bool vorbisBegins = (pg.flags & 2) && isVorbisHeader(pg.body, pg.bodySize, 1);
    bool nextHere = out && !d.starting && (d.next == 2 || (d.next == 1 && vorbisBegins));
    std::string before = (d.starting || nextHere) && out ? d.tracker.pages : std::string();
    uint32_t beforeSerial = d.tracker.serial;
    bool beforeFollowing = d.tracker.following;
    d.tracker.page(pg, nullptr);
    if (!out) return;
    if (nextHere) {  // split by song: the next song's file starts here, the way a recording starts
      d.next = 0;
      d.starting = true;
      d.waiting = false;
      if (nextFileStart && *nextFileStart == std::string::npos) *nextFileStart = out->size();
    }
    if (d.starting) {
      d.starting = false;
      bool streamBegins = (pg.flags & 2) != 0;
      if (streamBegins) {
        // the stream (or the next song's) starts right here: the file starts with it
      } else if (beforeFollowing && !before.empty() && pg.serial == beforeSerial) {
        *out += before;  // the headers in effect, then this page
      } else {
        d.waiting = true;  // no headers for this page's stream: start with the next stream that begins
      }
    }
    if (d.waiting) {
      if (!(pg.flags & 2)) return;
      d.waiting = false;
    }
    out->append((const char*)pg.data, pg.size);
  });
}

}  // namespace wd
