// Internal: real radio models from research, one compact data row each (core/dsp_model_table.h), and
// the voicer that turns a row's physical facts into sound-engine settings (voiceModel, core/profiles.cpp).
//
// How a row becomes a sound:
//   - its type and facts set the design: the band it is heard on (from its bands), receiver bandwidth
//     (bands, circuit, AM filter), speaker resonance and top end (speaker size, count, tweeters, cabinet),
//     amplifier, hum and hiss (circuit, power, audio watts, era), AGC, detector and features; a model with
//     no researched year is voiced as typical for its kind (typicalYear) and shows no era;
//   - its family (brand + family) adds a voicing signature: where its speaker resonates, its top end, two
//     cabinet/driver peaks, reflections, hiss and drive. Families sound clearly different from each other;
//   - its model string adds a variant's small, believable differences within the family (revisions);
//   - `voice` adjusts a model famous for something, as data ("bass+4,hi*1.2"; see applyVoice).
// Nothing is written per model in code: tools/gen_model_table.py writes the rows from the research. salt
// and vsalt re-roll a family's signature or a variant's differences when the checks find two radios too
// alike (make dsp-salts: tools/dsp_demo --fix-salts).
#pragma once
#include <string>

#include "dsp_profiles.h"

namespace wd {
namespace dsp {

// Bands a model receives (several may be set); the voicer picks the band it is heard on.
enum : unsigned {
  bAM = 1u << 0,
  bFM = 1u << 1,
  bSW = 1u << 2,     // shortwave
  bLW = 1u << 3,     // longwave
  bWX = 1u << 4,     // NOAA weather band
  bAir = 1u << 5,    // aircraft band
  bTV = 1u << 6,     // TV sound
  bHD = 1u << 7,     // HD Radio
  bDAB = 1u << 8,    // DAB / DAB+
  bSat = 1u << 9,    // satellite radio
  bNet = 1u << 10,   // internet radio, Wi-Fi, smart speaker
  bBT = 1u << 11,    // Bluetooth
  bCB = 1u << 12,    // CB (AM)
  bSSB = 1u << 13,   // single sideband
  bNFM = 1u << 14,   // two-way narrowband FM (FRS/GMRS, ham handhelds)
  bScan = 1u << 15,  // public-service scanner
};

// Cabinet (0 = typical for the type).
enum : unsigned char { cabTypical, cabPlastic, cabWood, cabBakelite, cabMetal, cabLeather, cabRubber, cabFabric,
                       cabDashboard, cabConsole, cabCount };
// Power (0 = typical for the type).
enum : unsigned char { pwTypical, pwMains, pwBattery, pwMainsBattery, pwCar, pwCrank, pwCount };
// Circuit (0 = typical for the era).
enum : unsigned char { ckTypical, ckCrystal, ckTube, ckTransistor, ckIC, ckDSP, ckCount };

// Features (several may be set).
enum : unsigned {
  ftSync = 1u << 0,          // synchronous AM detector
  ftDspNr = 1u << 1,         // DSP noise reduction
  ftBassBoost = 1u << 2,     // bass boost / "mega bass", heard on
  ftSoftMute = 1u << 3,      // DSP receiver: turns the noise down on weak signals
  ftEarphone = 1u << 4,      // no speaker: heard on earphones or headphones
  ftPorted = 1u << 5,        // ported box or passive radiator: deeper, steeper bass
  ftHangAgc = 1u << 6,       // AGC hang (single-sideband rigs)
  ftClockMotor = 1u << 7,    // synchronous-motor clock: a faint mains hum
  ftHiFi = 1u << 8,          // component hi-fi, heard through good home speakers
  ftHandheld = 1u << 9,      // held in the hand or worn: no room around it
  ftNarrowAm = 1u << 10,     // AM heard through a narrow filter
};

struct ModelRow {
  const char* id;          // permanent once released: saved settings use it
  const char* type;        // category id: vintage, transistor, clock, portable, boombox, weather, car, home,
                           // digital, shortwave, transceiver, modern
  const char* brand;       // the maker as people know it ("General Electric")
  const char* model;       // as the maker printed it ("7-4612A")
  const char* family;      // models that share a design ("7-4612"); "" = a model of its own
  const char* era;         // "1990s", "1978", "1954–1962"; "" = not known (voiced as typical for the type)
  unsigned bands;          // b* bits
  unsigned char stereo;    // 1: stereo (FM or digital)
  float speakerIn;         // main speaker in inches (an oval: its geometric mean); 0 = typical for the type
  unsigned char speakers;  // how many main speakers; 0 = typical
  unsigned char tweeters;  // 1: has tweeters
  unsigned char cabinet, power, circuit;  // cab*, pw*, ck*
  float watts;             // audio power per channel in watts, as researched; 0 = not known
  float amKHz;             // AM audio bandwidth in kHz (SSB rigs: the SSB audio top); 0 = typical
  signed char agc;         // -1 typical, 0 none, 1 light, 2 strong
  unsigned features;       // ft* bits
  unsigned char salt;      // re-rolls the family's voicing signature (same on every row of a family)
  unsigned char vsalt;     // re-rolls this variant's differences within its family
  const char* voice;       // voicing adjustments for a model famous for its sound ("" = none)
  const char* name;        // display name; "" = short brand + model ("GE 7-4612A")
  const char* desc;        // "Modeled on the ...": only researched facts
};

// The researched models (dsp_model_table.h).
const ModelRow* modelRows(size_t& count);

// Row -> sound-engine settings. Unknown words in `voice` are listed in *voiceErrors when given.
ProfileDef voiceModel(const ModelRow& r, std::string* voiceErrors = nullptr);
// "1990s" -> 1995, "1978" -> 1978, "1950s-60s" -> 1960; 0 if no year.
int eraYear(const std::string& era);
// The year a model with no researched year is voiced as: typical for its kind (and, for pocket radios, its bands).
int typicalYear(const std::string& type, unsigned bands);
// "General Electric" -> "GE"; "Radio Shack (Realistic)", "(Optimus)", "(Archer)", "(Micronta)" and any other
// "Radio Shack (X)" -> "X"; others unchanged.
std::string shortBrand(const std::string& brand);

}  // namespace dsp
}  // namespace wd
