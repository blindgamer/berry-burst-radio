// Recording: a station saved to a file, as you hear it (with or without the radio sound) as AAC (.m4a), FLAC or
// WAV, or its stream exactly as the station sends it (MP3, AAC or Ogg, nothing converted).
// The audio thread (what you hear) or the connection thread (the stream) hands the audio to a Recording, which
// writes it on a thread of its own, so a slow disk never makes the sound stutter.
// Split by song: a file for each song, "01 Artist - Title.m4a" and so on, in a folder of the recording's own. The
// player says where each song starts (when its sound is heard, not when its title arrives, which can be up to a
// buffer's length earlier); a file waits for its title to hold 5 seconds, so a jingle or a corrected title goes
// with the song after it instead of getting a file of its own.
#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "common.h"
#include "decoder.h"
#include "encoder.h"

namespace wd {

enum class RecordWhat { WhatYouHear = 0, StationSound = 1, StreamAsSent = 2 };
enum class RecordFormat { M4A = 0, FLAC = 1, WAV = 2 };
constexpr int kAacKbps[] = {96, 128, 160, 192};  // what the AAC encoders of both platforms make
constexpr int kDefaultAacKbps = 192;

struct RecordOptions {
  RecordWhat what = RecordWhat::WhatYouHear;
  RecordFormat format = RecordFormat::M4A;
  int aacKbps = kDefaultAacKbps;
  std::string folder;    // made if missing
  std::string baseName;  // file name without its extension; " (2)" and so on is added when it is taken
  std::string station;   // the station's name, for the file's tags
  bool splitBySong = false;  // a file for each song, in a folder named baseName
  std::string song;          // split by song: the song playing as the recording starts, "" when none is known
};

struct RecordingStatus {
  bool active = false;    // taking audio now
  bool finished = false;  // the file is closed
  std::string path;       // "" until the file exists (the station's own stream: once its first bytes come); split
                          // by song: the file being written, else the last one saved
  std::string folder;     // split by song: the recording's own folder
  int files = 0;          // files saved, the one being written included
  std::string song;       // split by song: the song in the file being written
  double seconds = 0;     // audio in the files so far
  int64_t bytes = 0;
  std::string error;      // why it stopped early, "" when it ended normally
  RecordOptions options;
};

std::string recordWhatTitle(RecordWhat w);      // "What you hear, with the radio sound"
std::string recordFormatTitle(RecordFormat f);  // "AAC (an .m4a file)"
std::string durationWords(double seconds);      // "1 hour 3 minutes", "3 minutes 12 seconds", "8 seconds"
std::string sizeWords(int64_t bytes);           // "4.5 MB"
// A file name for a recording: "WiLD 94.1 (WLLD, Tampa) 2026-12-11 16.05", safe on Mac and Windows. Split by song
// it names the recording's folder, with a shorter station name (paths on Windows stay under 260 characters).
std::string recordingBaseName(const std::string& station, int64_t unixSec, size_t maxStation = 110);
// One song's file in a recording split by song, without its extension: "03 Artist - Title".
std::string songFileName(int number, const std::string& song);
// "Artist - Title": artist "Artist", title "Title". Without " - ", all of it is the title.
void splitSongTitle(const std::string& song, std::string& artist, std::string& title);

// Writes interleaved float samples (-1..1) to a file.
class PcmFileWriter {
 public:
  virtual ~PcmFileWriter() {}
  virtual const char* extension() const = 0;  // ".wav"
  virtual bool open(const std::string& path, int rate, int channels, std::string& err) = 0;
  virtual bool write(const float* pcm, int frames, std::string& err) = 0;
  virtual bool close(std::string& err) = 0;
  virtual int64_t bytes() const = 0;
};
std::unique_ptr<PcmFileWriter> makeWavWriter();  // 16-bit PCM
std::unique_ptr<PcmFileWriter> makeFlacWriter(const std::string& title, const std::string& artist);  // 16-bit
// AAC-LC in an MPEG-4 audio file. Other sample rates than 44.1 and 48 kHz are converted to 48 kHz first.
std::unique_ptr<PcmFileWriter> makeM4aWriter(int kbps, const std::string& title, const std::string& artist);

class Recording {
 public:
  Recording(const RecordOptions& o, int outputRate);
  ~Recording();
  // Makes the folder and, for sound recordings, the file; starts the writing thread.
  bool start(std::string& err);
  RecordWhat what() const { return opt_.what; }
  // The audio thread: what you hear, or the station before the radio sound. Never blocks or allocates.
  void pushPcm(const float* stereo, int frames);
  // The connection thread: the station's bytes as received, and how much audio they hold.
  void pushBytes(const uint8_t* data, size_t n, Codec codec, double seconds);
  // Split by song, for sound (what you hear, or the station's sound): the next song starts once this many more
  // frames have been handed over (the sound still waiting in the player's buffer to be heard).
  void songChange(const std::string& song, int64_t framesFromNow);
  // Split by song, for the station's stream: the bytes handed over from now on are the next song's.
  void songChangeBytes(const std::string& song);
  // The player's buffer was emptied (the connection dropped): a song waiting in it starts with the next sound.
  void songChangesNow();
  bool splitsBySong() const { return opt_.splitBySong; }
  void finish();      // takes no more audio; the file is finished on the writing thread
  bool done() const { return done_.load(); }  // the writing thread has closed the file
  RecordingStatus status() const;

 private:
  struct SongMark {
    int64_t at;  // frames handed over before the song starts
    std::string song;
  };
  struct Piece {  // the stream's bytes, in the order they came; newSong: the song's file starts with them
    std::string bytes;
    double seconds = 0;
    Codec codec = Codec::Unknown;
    bool newSong = false;
    std::string song;
  };
  void run();
  void waitForFirstSong();
  bool makeSongFolder(std::string& err);
  std::string fileTitle() const;  // the song, else the station
  std::unique_ptr<PcmFileWriter> newPcmWriter() const;
  bool uniquePath(const std::string& ext, std::string& path, std::string& err);
  void setSong(const std::string& song);
  void fileOpened(const std::string& path);
  void fileClosed(bool hadSound, int64_t fileBytes);  // a file without sound is taken away
  // sound
  void writeSound(std::vector<float>& buf);
  void soundSongChange(const std::string& song);
  bool writeSoundFrames(const float* p, size_t frames, bool counted = false);
  bool openSoundFile();
  void closeSoundFile();
  bool endSoundHold();
  // the stream
  void writeStream();
  void streamSongChange(const std::string& song);
  bool writeStreamBytes(const std::string& bytes, double seconds, Codec codec, bool counted = false);
  bool openStreamFile(Codec codec, std::string& err);
  void closeStreamFile();
  bool endStreamHold();
  void fail(const std::string& why);

  RecordOptions opt_;
  int rate_;
  std::unique_ptr<StereoRing> ring_;
  std::unique_ptr<PcmFileWriter> pcm_;
  FILE* raw_ = nullptr;
  std::thread thread_;
  std::atomic<bool> finishing_{false}, done_{false}, failed_{false};
  std::atomic<int64_t> dropped_{0};  // frames the audio thread could not hand over (the disk fell behind)
  std::atomic<int64_t> handed_{0};   // frames the audio thread handed over
  std::string dir_;                  // split by song: the recording's folder (made by start, then only read)
  mutable std::mutex m_;
  std::deque<SongMark> marks_;       // guarded by m_: songs to come (sound)
  std::deque<Piece> piecesIn_;       // guarded by m_: the stream's bytes not yet written
  size_t queued_ = 0;                // guarded by m_
  std::string path_, error_, song_;  // guarded by m_ (song_ is written only by the writing thread)
  int files_ = 0;                    // guarded by m_
  double seconds_ = 0;               // guarded by m_
  int64_t bytes_ = 0;                // guarded by m_
  // the writing thread's own
  int fileNo_ = 1;                   // split by song: the number of the file being written (or held)
  int savedFiles_ = 0;
  std::string lastSaved_;
  double fileSeconds_ = 0;           // sound in the file being written
  int64_t fileBytes_ = 0, closedBytes_ = 0;
  int64_t taken_ = 0;                // frames taken from ring_
  bool holding_ = false;             // a song's start waits for its title to hold (split by song)
  std::string holdSong_;
  std::vector<float> holdSound_;
  int64_t holdUntil_ = 0, holdEnd_ = 0;      // sound: in frames taken
  std::string holdBytes_;
  double holdSeconds_ = 0, sinceSong_ = 0;   // the stream: in seconds of sound
  Codec holdCodec_ = Codec::Unknown;
};

}  // namespace wd
