// MP3 / ADTS frame parsing, ID3, sniffing.
#include "frames.h"

#include <algorithm>
#include <cstring>

#include "common.h"

namespace wd {

static const int kMp3Rates[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};
static const int kMp3Bitrates[2][3][15] = {
    {  // MPEG-1: layer 1, 2, 3
     {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
     {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
     {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320}},
    {  // MPEG-2 / 2.5: layer 1, 2, 3
     {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
     {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
     {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}}};
static const int kAdtsRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};

bool parseMp3Header(const uint8_t* p, size_t avail, FrameInfo& f) {
  if (avail < 4) return false;
  if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
  int ver = (p[1] >> 3) & 3;    // 0 = 2.5, 1 = reserved, 2 = MPEG-2, 3 = MPEG-1
  int layer = (p[1] >> 1) & 3;  // 1 = L3, 2 = L2, 3 = L1
  if (ver == 1 || layer == 0) return false;
  int bri = (p[2] >> 4) & 15;
  int sri = (p[2] >> 2) & 3;
  if (bri == 0 || bri == 15 || sri == 3) return false;
  int pad = (p[2] >> 1) & 1;
  int vrow = ver == 3 ? 0 : (ver == 2 ? 1 : 2);
  int sr = kMp3Rates[vrow][sri];
  int lidx = layer == 3 ? 0 : (layer == 2 ? 1 : 2);  // L1, L2, L3
  int br = kMp3Bitrates[ver == 3 ? 0 : 1][lidx][bri];
  int len;
  int samples;
  if (lidx == 0) {
    len = (12 * br * 1000 / sr + pad) * 4;
    samples = 384;
  } else if (lidx == 1) {
    len = 144 * br * 1000 / sr + pad;
    samples = 1152;
  } else {
    bool mpeg1 = ver == 3;
    len = (mpeg1 ? 144 : 72) * br * 1000 / sr + pad;
    samples = mpeg1 ? 1152 : 576;
  }
  if (len < 21) return false;
  f.codec = Codec::MP3;
  f.length = len;
  f.headerLen = 4;
  f.sampleRate = sr;
  f.channels = ((p[3] >> 6) & 3) == 3 ? 1 : 2;
  f.samples = samples;
  f.bitrateKbps = br;
  return true;
}

bool parseAdtsHeader(const uint8_t* p, size_t avail, FrameInfo& f) {
  if (avail < 7) return false;
  if (p[0] != 0xFF || (p[1] & 0xF6) != 0xF0) return false;
  int protectionAbsent = p[1] & 1;
  int profile = (p[2] >> 6) & 3;
  int sfi = (p[2] >> 2) & 15;
  if (sfi >= 13) return false;
  int ch = ((p[2] & 1) << 2) | (p[3] >> 6);
  int len = ((p[3] & 3) << 11) | (p[4] << 3) | (p[5] >> 5);
  int hdr = protectionAbsent ? 7 : 9;
  if (len < hdr + 1) return false;
  int blocks = (p[6] & 3) + 1;
  f.codec = Codec::AAC;
  f.length = len;
  f.headerLen = hdr;
  f.sampleRate = kAdtsRates[sfi];
  f.channels = ch == 7 ? 8 : (ch == 0 ? 2 : ch);
  f.samples = 1024 * blocks;
  f.aacObjectType = profile + 1;
  f.aacRateIndex = sfi;
  f.aacChannelConfig = ch;
  f.bitrateKbps = 0;
  return true;
}

long id3TagSize(const uint8_t* p, size_t avail) {
  if (avail < 3) return -1;
  if (memcmp(p, "ID3", 3) != 0) return 0;
  if (avail < 10) return -1;
  if ((p[6] | p[7] | p[8] | p[9]) & 0x80) return 0;  // not syncsafe: not a real tag
  long size = ((long)p[6] << 21) | ((long)p[7] << 14) | ((long)p[8] << 7) | (long)p[9];
  long total = 10 + size + ((p[5] & 0x10) ? 10 : 0);
  return total;
}

Sniffed sniffAudio(const uint8_t* p, size_t n, size_t* offset) {
  if (offset) *offset = 0;
  size_t i = 0;
  // skip leading ID3 tags
  for (;;) {
    long t = id3TagSize(p + i, n - i);
    if (t <= 0) break;
    if ((size_t)t > n - i) return Sniffed::Unknown;  // need more data
    i += (size_t)t;
  }
  if (n - i >= 4 && memcmp(p + i, "OggS", 4) == 0) return Sniffed::Ogg;
  if (n - i >= 4 && memcmp(p + i, "fLaC", 4) == 0) return Sniffed::Flac;
  if (n - i >= 8 && (memcmp(p + i + 4, "ftyp", 4) == 0 || memcmp(p + i + 4, "styp", 4) == 0 || memcmp(p + i + 4, "moof", 4) == 0))
    return Sniffed::Mp4;
  {
    std::string head((const char*)p + i, std::min<size_t>(n - i, 256));
    std::string low = toLower(head);
    if (low.find("<html") != std::string::npos || low.find("<!doctype") != std::string::npos) return Sniffed::Html;
  }
  for (; i + 9 < n; ++i) {
    if (p[i] != 0xFF) continue;
    FrameInfo a, b;
    if (parseAdtsHeader(p + i, n - i, a)) {
      size_t j = i + (size_t)a.length;
      if (j + 7 <= n && parseAdtsHeader(p + j, n - j, b) && b.sampleRate == a.sampleRate) {
        if (offset) *offset = i;
        return Sniffed::AAC;
      }
    }
    if (parseMp3Header(p + i, n - i, a)) {
      size_t j = i + (size_t)a.length;
      if (j + 4 <= n && parseMp3Header(p + j, n - j, b) && b.sampleRate == a.sampleRate) {
        if (offset) *offset = i;
        return Sniffed::MP3;
      }
    }
  }
  return Sniffed::Unknown;
}

size_t firstFrameStart(const uint8_t* p, size_t n, Codec codec) {
  if (codec != Codec::MP3 && codec != Codec::AAC) return n;
  bool aac = codec == Codec::AAC;
  for (size_t i = 0; i + 4 <= n; ++i) {
    if (p[i] != 0xFF) continue;
    FrameInfo a, b;
    if (!(aac ? parseAdtsHeader(p + i, n - i, a) : parseMp3Header(p + i, n - i, a)) || a.length <= 0) continue;
    size_t j = i + (size_t)a.length;
    if (j + (aac ? 7 : 4) > n) continue;
    if ((aac ? parseAdtsHeader(p + j, n - j, b) : parseMp3Header(p + j, n - j, b)) && b.sampleRate == a.sampleRate &&
        b.channels == a.channels)
      return i;
  }
  return n;
}

bool validUtf8(const std::string& s) {
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = (unsigned char)s[i];
    int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (n < 0) return false;
    if (i + (size_t)n >= s.size() + (n ? 0 : 1)) return false;
    for (int k = 1; k <= n; ++k)
      if (i + (size_t)k >= s.size() || ((unsigned char)s[i + (size_t)k] >> 6) != 2) return false;
    i += (size_t)n + 1;
  }
  return true;
}

std::string latin1ToUtf8(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c < 0x80) {
      out += (char)c;
    } else {
      out += (char)(0xC0 | (c >> 6));
      out += (char)(0x80 | (c & 0x3F));
    }
  }
  return out;
}

std::string parseIcyTitle(const std::string& metaIn) {
  std::string meta = metaIn;
  size_t z = meta.find('\0');
  if (z != std::string::npos) meta.resize(z);
  size_t a = meta.find("StreamTitle='");
  if (a == std::string::npos) return std::string();
  a += 13;
  size_t b = meta.find("';", a);
  if (b == std::string::npos) b = meta.rfind('\'');
  if (b == std::string::npos || b < a) b = meta.size();
  std::string t = meta.substr(a, b - a);
  if (!validUtf8(t)) t = latin1ToUtf8(t);
  t = cleanText(t);
  if (t == "-" || t == " - ") t.clear();
  return t;
}

static std::string utf16ToUtf8(const uint8_t* p, size_t n, bool bigEndian) {
  std::string out;
  for (size_t i = 0; i + 1 < n; i += 2) {
    uint32_t c = bigEndian ? (uint32_t)(p[i] << 8 | p[i + 1]) : (uint32_t)(p[i + 1] << 8 | p[i]);
    if (c == 0) break;
    if (c >= 0xD800 && c <= 0xDBFF && i + 3 < n) {
      uint32_t lo = bigEndian ? (uint32_t)(p[i + 2] << 8 | p[i + 3]) : (uint32_t)(p[i + 3] << 8 | p[i + 2]);
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
        i += 2;
      }
    }
    if (c < 0x80) {
      out += (char)c;
    } else if (c < 0x800) {
      out += (char)(0xC0 | (c >> 6));
      out += (char)(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += (char)(0xE0 | (c >> 12));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    } else {
      out += (char)(0xF0 | (c >> 18));
      out += (char)(0x80 | ((c >> 12) & 0x3F));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    }
  }
  return out;
}

static std::string id3Text(const uint8_t* p, size_t n) {
  if (n < 1) return std::string();
  uint8_t enc = p[0];
  ++p;
  --n;
  std::string s;
  if (enc == 1 && n >= 2) {
    bool be = !(p[0] == 0xFF && p[1] == 0xFE);
    bool bom = (p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF);
    s = utf16ToUtf8(p + (bom ? 2 : 0), n - (bom ? 2 : 0), be);
  } else if (enc == 2) {
    s = utf16ToUtf8(p, n, true);
  } else {
    s.assign((const char*)p, n);
    size_t z = s.find('\0');
    if (z != std::string::npos) s.resize(z);
    if (enc == 0 && !validUtf8(s)) s = latin1ToUtf8(s);
  }
  return cleanText(s);
}

std::string id3Title(const uint8_t* p, size_t len) {
  long total = id3TagSize(p, len);
  if (total <= 10 || (size_t)total > len) return std::string();
  int ver = p[3];
  size_t i = 10;
  if (p[5] & 0x40) {  // extended header
    if (len < 14) return std::string();
    size_t ext = ver >= 4 ? (size_t)(((p[10] & 0x7F) << 21) | ((p[11] & 0x7F) << 14) | ((p[12] & 0x7F) << 7) | (p[13] & 0x7F))
                          : (size_t)((p[10] << 24) | (p[11] << 16) | (p[12] << 8) | p[13]) + 4;
    i += ext;
  }
  std::string title, artist;
  size_t end = (size_t)total;
  while (i + 10 <= end && ver >= 3) {
    const uint8_t* f = p + i;
    if (f[0] == 0) break;
    size_t fs = ver >= 4 ? (size_t)(((f[4] & 0x7F) << 21) | ((f[5] & 0x7F) << 14) | ((f[6] & 0x7F) << 7) | (f[7] & 0x7F))
                         : (size_t)((f[4] << 24) | (f[5] << 16) | (f[6] << 8) | f[7]);
    if (i + 10 + fs > end) break;
    if (memcmp(f, "TIT2", 4) == 0) title = id3Text(f + 10, fs);
    if (memcmp(f, "TPE1", 4) == 0) artist = id3Text(f + 10, fs);
    i += 10 + fs;
  }
  if (!artist.empty() && !title.empty()) return artist + " - " + title;
  return title;
}

}  // namespace wd
