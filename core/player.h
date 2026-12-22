// Plays one station: connects (playlists, ICY/Shoutcast/Icecast, HLS), decodes, buffers, runs the
// radio sound engine and keeps the stream alive. When a stream drops it reconnects; when the address
// stops working it looks the station up again in the directory (new stream address, or the station
// was taken over / renamed) and switches to that connection, reporting it as an event. A NOAA Weather
// Radio stream that stops answering hands over to a backup stream of the same transmitter, if it has one.
#pragma once
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "radio_dsp.h"
#include "recorder.h"
#include "station.h"

namespace wd {

class Directory;
class AudioOutput;

// Tests only: makes Player::init use this instead of the platform's sound output.
void setAudioOutputFactoryForTesting(std::function<std::unique_ptr<AudioOutput>()> factory);

enum class PlayState { Stopped, Connecting, Buffering, Playing, Reconnecting, Failed };
const char* playStateName(PlayState s);  // "Stopped", "Connecting", "Buffering", "Playing", ...

struct PlayerStatus {
  PlayState state = PlayState::Stopped;
  Station station;          // current station (updated if it moved)
  std::string title;        // now playing (song or show) from the stream, "" if none
  std::string streamInfo;   // "HE-AAC 64 kbps, 48 kHz, stereo"
  std::string message;      // one status sentence: "Connecting to WXPN...", "Reconnecting (attempt 2)..."
  int bufferedMs = 0, bufferTargetMs = 0;
  float levelL = 0, levelR = 0;  // output peak 0..1
  float signal = 1;              // simulated reception 0..1 (1 for original sound)
  int hdLock = 0;                // an HD radio is locking on: 1 main program (analog meanwhile), 2 sub-channel
};

// BackupStream: a weather stream that isn't answering handed over to a backup stream of the same transmitter
// (WeatherBackups). Unlike StationMoved, nothing about the stream chosen changes: favorites, recents and Play
// keep it.
enum class PlayerEventKind { StateChanged, TitleChanged, StationMoved, StationReplaced, Error, RecordingFinished,
                             BackupStream };
struct PlayerEvent {
  PlayerEventKind kind = PlayerEventKind::StateChanged;
  PlayState state = PlayState::Stopped;
  std::string text;    // sentence suitable for a screen-reader announcement ("" for BackupStream: nothing to say)
  Station station;     // StationMoved / StationReplaced / BackupStream: the station playing now
  std::string oldKey;  // StationMoved / StationReplaced / BackupStream: Station::key() before the change
  RecordingStatus recording;  // RecordingFinished: the file as saved (error says why it stopped early)
};

// NOAA Weather Radio backups. A weather stream's backup streams are the other streams of the same transmitter on
// the app's own list (catalogTransmitterStreams): the same broadcast, for the same area, never another
// transmitter's. When the stream playing stops answering, the player goes to the next one in turn; a stream with no
// backup never switches. Nothing comes off the list because of it, and the stream chosen stays chosen: Play, or
// choosing it again, starts with it.
class WeatherBackups {
 public:
  explicit WeatherBackups(const Station& chosen);  // looks the transmitter's streams up on the list
  WeatherBackups(const Station& chosen, const std::vector<Station>& transmitterStreams);  // for the self-test
  bool any() const { return ring_.size() > 1; }  // it has a backup stream
  size_t count() const { return ring_.size(); }  // the transmitter's streams, the one chosen among them
  // After `failing` stopped answering: the next stream to try, in turn. false when every stream has been tried
  // since one last played: that round is over (the player waits a while), and the next call starts another.
  bool next(const Station& failing, Station& out);
  void playedWell(const Station& playing);  // it played: the next round starts from it

 private:
  std::vector<Station> ring_;    // the stream chosen first, then the others in the list's order
  std::set<std::string> tried_;  // Station::key() of those tried this round
};

class Player {
 public:
  explicit Player(Directory* directory);
  ~Player();
  bool init(std::string& err);  // opens the audio device; it keeps running (silence when stopped)
  void shutdown();

  void play(const Station& s);
  void stop();
  bool active() const;  // connecting, buffering, playing or reconnecting

  void setVolume(float v);  // 0..1, perceptual curve inside
  float volume() const;
  void setMuted(bool m);
  bool muted() const;
  void setDsp(const DspSettings& s);
  void setBufferMs(int ms);         // how much audio to gather before playing (1000..15000)
  void setAutoReconnect(bool on);   // reconnect + follow moved/taken-over stations
  void setTuningSounds(bool on);    // between-stations static while connecting (radio profiles only)

  // Recording (recorder.h): saves the station playing now to a file. It ends when you stop it, stop playing or
  // play another station (a RecordingFinished event follows once the file is closed). False, with err, when it
  // can't start. After a sound-card change it goes on in a new file.
  bool startRecording(const RecordOptions& o, std::string& err);
  void stopRecording();
  bool recording() const;                  // taking audio now
  RecordingStatus recordingStatus() const; // the recording taking audio, else the last one finished

  PlayerStatus status() const;      // any thread, cheap
  bool popEvent(PlayerEvent& e);    // UI thread polls
  int outputRate() const;
  std::string outputDevice() const;

  struct Impl;
 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace wd
