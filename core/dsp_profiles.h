// Internal: the sound-engine parameters behind each radio profile (core/profiles.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "radio_dsp.h"

namespace wd {
namespace dsp {

enum class Amp : unsigned char { Clean, Tube, Transistor, IC, Crystal };
enum class Codec : unsigned char { None, HD1, HDSub, DABPlus, DABMP2, Satellite, Bluetooth, Stream };
enum class Hum : unsigned char { None, TubeFullWave, ACDC, Transformer, Vibrator, ClockMotor };

constexpr int kMaxPeaks = 6;  // peak/dip filters a radio may use

struct PeakSpec {
  float hz = 0, db = 0, q = 1;
};

struct ProfileParams {
  bool passthrough = false;  // "original": no processing at all

  // Receiver: audio bandwidth after detection.
  float rxLow = 0;   // Hz, 2nd-order high-pass, 0 = none
  float rxHigh = 0;  // Hz, Butterworth low-pass, 0 = none
  int rxOrder = 4;   // 2, 4, 6, 8
  float stereoWidth = 1.0f;  // stereo radios: 0 mono .. 1 full
  float agc = 0, agcAttackMs = 10, agcReleaseMs = 300;  // amount 0..1

  // Reception character (multipliers on the band model).
  float staticAmt = 1.0f, fadeAmt = 1.0f;
  float fragility = 0;  // shifts the reception knob toward weak (portables, fringe sets)
  bool multipath = false;  // FM flutter in a moving car
  bool ignition = false;   // engine ignition ticks (old cars on AM)
  bool whine = false;      // alternator whine (car)
  bool softMute = false;   // DSP radios turn the noise down when weak
  bool hdBlend = false;    // HD: blend to analog FM when the digital signal is lost (else drop out)
  float blendMisalignMs = 0;  // HD: largest analog/digital time misalignment heard (audible jump on blend)
  float hdAcquireSec = 4.5f;  // HD: seconds from tuning to digital lock (analog FM, or silence on HD2+, until then)
  float hdBlendSec = 0.3f;    // HD: analog<->digital crossfade time (short = abrupt switch)
  float hdHold = 0;           // HD: + keeps digital to weaker signals, - falls back to analog sooner
  float fmRelay = 0;          // digital receiver heard through an FM transmitter: FM hiss level
  Codec codec = Codec::None;
  float codecQuality = 1.0f;  // 0 worst .. 1 best
  bool syncDetector = false;  // shortwave: synchronous AM detection, no selective-fading distortion
  float dspNr = 0;            // DSP noise reduction 0..1 (mono radios)
  float agcHangMs = 0;        // AGC hang: single-sideband rigs hold their gain between words
  float txProcess = 0;        // far-end transmitter compression/clipping 0..1 (CB, ham, two-way)

  // Amplifier.
  Amp amp = Amp::Clean;
  float drive = 1.0f, crossover = 0, headroom = 1.0f, asym = 0;
  Hum hum = Hum::None;
  float humLevel = 0;
  float hiss = 0;  // amplifier hiss (rms)

  // Speaker and cabinet.
  float spkFs = 0, spkQ = 0.707f;  // resonant high-pass at the speaker resonance, 0 = none
  int spkOrder = 2;                // 4 = ported / passive radiator (steeper below fs)
  float spkHigh = 0, spkHighQ = 0.707f;  // high roll-off, 0 = none
  PeakSpec peaks[kMaxPeaks];  // speaker, cabinet and voicing peaks or dips
  int peakCount = 0;
  float excursion = 0;  // small-speaker bass overload, 0..1
  float boxMs = 0, boxFb = 0, boxMix = 0;  // short cabinet reflections
  float outTrim = 1.0f;
};

struct ProfileDef {
  RadioProfileInfo info;
  ProfileParams p;
  // Models that share one design (a family's variants may sound close); "" = a radio of its own.
  std::string family;
  bool researched = false;  // voiced from researched facts (dsp_model_table.h)
};

const std::vector<ProfileDef>& profileDefs();
int profileIndex(const std::string& id);  // -1 if unknown

// For tools/dsp_demo only, while no RadioDsp exists (not in the app): puts another voicing of catalog
// radio idx in its place, e.g. a researched model with a new salt, and forgets its loudness calibration,
// so that the next RadioDsp plays and measures it. Put the original back the same way.
void replaceProfileForTest(int idx, const ProfileDef& d);  // radio_dsp.cpp
void setProfileDefForTest(size_t idx, const ProfileDef& d);  // profiles.cpp: the catalog part only

// Changes whenever anything that sets a radio's loudness changes (its settings or the engine's
// calibration version): the precomputed calibration table (dsp_caltable.h) is only used on a match.
uint32_t profileFingerprint(const ProfileDef& d);

// Response (dB) of a radio's fixed filters (receiver, speaker, peaks, cabinet reflections) at the given
// frequencies, as the engine sets them up at sample rate fs. For quick checks of how alike two voicings are.
std::vector<double> paramsResponseDb(const ProfileParams& p, double fs, const std::vector<double>& hz);
std::vector<double> profileResponseDb(int idx, double fs, const std::vector<double>& hz);

// ---- Loudness calibration (radio_dsp.cpp) ----
// Each radio is measured once per sample rate so that it plays as loud as the original. A measurement
// takes about 40 ms, so the common rates are precomputed in dsp_caltable.h (tools/dsp_demo
// --write-caltable): an entry is used only while its fingerprint matches the radio as it is now.
struct CalValue {
  float makeup = 1.0f;  // output gain that matches the original's loudness, between music and speech
  float sRef = 0.0f;    // filter loss (dB) of that midpoint program, as the keeper measures it
  float alpha = 0.0f;   // how much of a change in filter loss shows up in the radio's loudness
};
struct CalTableEntry {
  const char* id;
  int rate;
  int sub;               // 1: an HD radio heard on a sub-channel (HD2..HD8)
  uint32_t fingerprint;  // profileFingerprint() of the radio when it was measured
  float makeup, sRef, alpha;
};
// The rates dsp_caltable.h covers.
constexpr int kCalTableRates[2] = {44100, 48000};
// Every (radio index, sub-channel) pair a sample rate needs.
std::vector<std::pair<int, bool>> calibrationVariants();
// Measures now (slow), on the calling thread.
CalValue measureRadioCalibration(int idx, double fs, bool sub);
// The precomputed value, if the table holds this radio as it is now, at exactly this rate.
bool tableCalibration(int idx, int rate, bool sub, CalValue& out);

}  // namespace dsp
}  // namespace wd
