// Ogg Vorbis, decoded by Berry Burst Radio's own code, so it plays the same on Mac and Windows (Windows has no
// Vorbis decoder of its own to count on). Written from the Vorbis I specification and the Ogg framing (RFC 3533):
//  - Ogg pages, checked by their CRC, and the packets in them, across pages, of one logical stream. A stream that
//    starts a new logical stream (Icecast does, at each song: a "chained" stream) starts over with its headers.
//  - The three Vorbis headers: identification, comment (where the song title is) and setup (codebooks, floors,
//    residues, mappings and modes).
//  - Audio packets: floor type 1, residue types 0, 1 and 2, channel coupling, the inverse MDCT (by a complex FFT a
//    quarter of the block's size) and the overlap-add of each block with the one before.
// Floor type 0 (no encoder has written it since 2002) isn't decoded: a stream that uses it says so.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include "decoder.h"

namespace wd {

// What the Ogg stream starting at p carries, from its first page: "vorbis", "opus", "flac", "speex", "theora",
// "other" (an Ogg page with something else), or "" (no whole Ogg page there).
std::string oggCodecName(const uint8_t* p, size_t n);

std::unique_ptr<Decoder> createVorbisDecoder();

// Watches the bytes of an Ogg Vorbis stream as they pass, without decoding them, for the song title in each
// comment header (Icecast sends a new one with each song).
class OggWatcher {
 public:
  OggWatcher();
  ~OggWatcher();
  void feed(const uint8_t* p, size_t n);
  bool takeTitle(std::string& title);  // true once per new title: "Artist - Title"
 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};

// Follows an Ogg stream page by page, in order, to make a recording of it that plays: a file can begin at any
// point of the stream, and then starts with the header pages of the stream in effect there, then whole pages.
class OggRecordFilter {
 public:
  OggRecordFilter();
  ~OggRecordFilter();
  void beginFile();  // the next pages go to a new file, which starts with the headers in effect
  // Split by song: a new file starts with the next stream to begin (the next song's first page, headers and all),
  // or, with atNextStream false, with the next page (after the headers in effect). feed says where it starts.
  void beginNextFile(bool atNextStream);
  void cancelNextFile();
  // The stream's next bytes, in order. With out, what goes in the file is appended to it; without, the bytes are
  // only followed (for the headers). When beginNextFile's file starts within them, *nextFileStart is where in out.
  void feed(const uint8_t* p, size_t n, std::string* out, size_t* nextFileStart = nullptr);
  void gap();  // some bytes were skipped: the page that was cut off is dropped
 private:
  struct Impl;
  std::unique_ptr<Impl> d_;
};

}  // namespace wd
