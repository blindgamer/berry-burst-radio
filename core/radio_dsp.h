// Radio sound engine: makes any stream sound like a particular radio (tube table radio, transistor
// pocket radio, clock radio, weather radio, car radio, boombox, HD Radio, shortwave, ham and CB
// transceivers, ...), generic types and radios modeled on real brands and models.
// The chain per profile: reception (band: AM/FM/HD/DAB/weather/shortwave/SSB/CB...) -> receiver
// bandwidth -> AGC -> amplifier (tube / transistor / IC, battery sag) -> speaker + cabinet -> room.
#pragma once
#include <memory>
#include <string>
#include <vector>

namespace wd {

// New values are only ever added at the end.
enum class Band { Direct, AM, FM, FMMono, HD, DAB, Weather, Shortwave, Longwave, Satellite, Scanner, SSB, CB, TwoWayFM };
const char* bandName(Band b);  // "Internet stream", "AM", "FM stereo", "FM mono", "HD Radio", "DAB digital", ...

enum class Room { None, Bedroom, Kitchen, LivingRoom, Car, Garage, Bathroom, Outdoors, Hall, Count };
const char* roomName(Room r);  // "No room", "Bedroom", ...

struct ProfileCategory {
  std::string id, name, description;
};

struct RadioProfileInfo {
  std::string id, categoryId, name, era, description;  // description: one or two plain sentences
  // The maker and model as people know them, for the Type -> Brand -> Model menus: brand "General Electric",
  // model "7-4612A". brand is "" for a typical radio of its era (no particular maker); model is then a short
  // descriptive name ("Flip-Number Clock Radio"). name stays the full display name ("GE 7-4612A").
  std::string brand, model;
  Band band = Band::Direct;
  bool stereo = false;          // the radio can play in stereo
  bool batteryPowered = false;  // the battery knob applies
  Room defaultRoom = Room::None;
};

constexpr const char* kOriginalProfileId = "original";
const std::vector<ProfileCategory>& profileCategories();    // display order; first is "original"
const std::vector<RadioProfileInfo>& radioProfiles();       // display order, grouped by category
const RadioProfileInfo* findProfile(const std::string& id);  // nullptr if unknown

// The user's knobs for a profile (stored per profile). Defaults = the radio as it was sold, good signal.
struct Adjustments {
  float reception = 0.85f;  // 1 perfect signal .. 0 barely there (static, fading, stereo->mono, digital dropouts)
  float tone = 0;           // -1 dark .. +1 bright (the radio's tone knob)
  float bass = 0;           // -1 .. +1
  float noise = 0;          // -1 .. +1 static/hiss relative to what the reception gives
  float drive = 0;          // -1 .. +1 how hard the amplifier is pushed (distortion)
  int room = -1;            // -1 profile default, else a Room value
  int battery = 0;          // 0 fresh, 1 low, 2 nearly dead (battery-powered radios only)
  bool operator==(const Adjustments& o) const {
    return reception == o.reception && tone == o.tone && bass == o.bass && noise == o.noise &&
           drive == o.drive && room == o.room && battery == o.battery;
  }
  bool operator!=(const Adjustments& o) const { return !(*this == o); }
};

struct DspSettings {
  std::string profileId = kOriginalProfileId;
  Adjustments adj;
  bool bypass = false;  // "Original sound" switch: no processing at all
  int mainsHz = 60;     // hum frequency of mains-powered vintage radios (50 or 60)
  int hdChannel = 0;  // 0 = main program or unknown; 2..8 = an HD2..HD8 sub-channel (no analog to fall back to)
};

class RadioDsp {
 public:
  explicit RadioDsp(int sampleRate);
  ~RadioDsp();
  void setSettings(const DspSettings& s);   // any thread; applied within one block without clicks
  void setTuning(float amount);             // any thread; 0..1 between-stations sound (static, whistles)
                                            // mixed in while connecting/buffering; 0 for "original"
                                            // (it does not mute the input: feed silence while tuning)
  void process(float* stereo, int frames);  // audio thread; in place; realtime-safe
                                            // call it only while a station plays or tunes: on plain
                                            // silence it adds the radio's idle hiss and hum
  void reset();                             // clear filter/delay state (e.g. new station); HD Radio
                                            // radios then start on analog FM and blend to digital
                                            // after a few seconds (HD2..HD8: silent until locked)
  float signalMeter() const;                // 0..1 simulated signal strength for the reception meter
  // After a new station an HD radio needs a few seconds to lock on: 0 = not locking, 1 = locking on to the
  // main program (it plays analog FM meanwhile), 2 = locking on to an HD2..HD8 sub-channel (quiet meanwhile).
  int hdLockState() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace wd
