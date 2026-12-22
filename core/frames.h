// MP3 and ADTS (AAC) frame headers, ID3 tags and codec sniffing — shared by the stream reader
// and the Windows decoder.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include "decoder.h"

namespace wd {

struct FrameInfo {
  Codec codec = Codec::Unknown;
  int length = 0;      // whole frame in bytes, header included
  int headerLen = 0;   // 4 (MP3), 7 or 9 (ADTS)
  int sampleRate = 0;
  int channels = 0;
  int samples = 0;     // per frame
  int bitrateKbps = 0; // MP3 only
  int aacObjectType = 0;  // ADTS: 1 = AAC Main, 2 = AAC-LC, 3 = SSR, 4 = LTP
  int aacRateIndex = 0;
  int aacChannelConfig = 0;
};

bool parseMp3Header(const uint8_t* p, size_t avail, FrameInfo& f);   // needs 4 bytes
bool parseAdtsHeader(const uint8_t* p, size_t avail, FrameInfo& f);  // needs 7 bytes
// Size of a complete ID3v2 tag starting at p (header + body + footer), 0 if none, -1 if more bytes needed.
long id3TagSize(const uint8_t* p, size_t avail);
// Finds the first position where two consecutive valid frames of one codec follow each other.
// Returns the codec (Unknown if none found) and sets offset. Also detects formats Berry Burst Radio can't play.
enum class Sniffed { Unknown, MP3, AAC, Ogg, Flac, Mp4, Html };
Sniffed sniffAudio(const uint8_t* p, size_t n, size_t* offset);
// Where the first whole frame of an MP3 or ADTS (AAC) stream starts in these bytes: a frame header with another
// one of the same stream right where that frame ends. n when there is none (or for another codec).
size_t firstFrameStart(const uint8_t* p, size_t n, Codec codec);
// "StreamTitle='Artist - Title';" -> "Artist - Title"; also handles Latin-1 metadata.
std::string parseIcyTitle(const std::string& meta);
// Title from an ID3v2 tag (TPE1 - TIT2), "" if none.
std::string id3Title(const uint8_t* p, size_t len);
bool validUtf8(const std::string& s);
std::string latin1ToUtf8(const std::string& s);

}  // namespace wd
