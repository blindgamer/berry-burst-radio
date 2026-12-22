// The radio catalog: every radio Berry Burst Radio can sound like, and the sound-engine settings behind it.
// Two sources: the hand-voiced radios below (typical radios of their era and radios modeled on real
// brands), and researched models, one data row each (dsp_model_table.h, voiced by voiceModel()).
// Order: by category; within one, the hand-voiced radios in the order below, then the researched ones.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

#include "dsp_model_table.h"
#include "dsp_models.h"
#include "dsp_profiles.h"

// The voicing arithmetic must come out the same on every platform (the precomputed calibration table
// matches radios by their settings): no fused multiply-adds.
#ifdef __clang__
#pragma clang fp contract(off)
#endif

namespace wd {

namespace {

using dsp::Amp;
using dsp::Codec;
using dsp::Hum;
using dsp::ProfileDef;

// Fluent builder so each radio reads as one line of settings.
struct B {
  ProfileDef d;
  B(const char* id, const char* cat, const char* name, const char* era, Band band, bool stereo, bool battery,
    Room room, const char* desc) {
    d.info.id = id;
    d.info.categoryId = cat;
    d.info.name = name;
    d.info.era = era;
    d.info.band = band;
    d.info.stereo = stereo;
    d.info.batteryPowered = battery;
    d.info.defaultRoom = room;
    d.info.description = desc;
    d.info.model = name;  // a typical radio of its era: no brand, the model is its description
    d.p.stereoWidth = stereo ? 1.0f : 0.0f;
  }
  // The maker and model as people know them (for the Type -> Brand -> Model menus).
  B& make(const char* brand, const char* model) {
    d.info.brand = brand;
    d.info.model = model;
    return *this;
  }
  B& rx(float lo, float hi, int order) {
    d.p.rxLow = lo;
    d.p.rxHigh = hi;
    d.p.rxOrder = order;
    return *this;
  }
  B& width(float w) {
    d.p.stereoWidth = w;
    return *this;
  }
  B& agc(float amount, float attackMs, float releaseMs) {
    d.p.agc = amount;
    d.p.agcAttackMs = attackMs;
    d.p.agcReleaseMs = releaseMs;
    return *this;
  }
  B& reception(float staticAmt, float fadeAmt, float fragility = 0) {
    d.p.staticAmt = staticAmt;
    d.p.fadeAmt = fadeAmt;
    d.p.fragility = fragility;
    return *this;
  }
  B& amp(Amp a, float drive, float headroom, float crossover = 0, float asym = 0) {
    d.p.amp = a;
    d.p.drive = drive;
    d.p.headroom = headroom;
    d.p.crossover = crossover;
    d.p.asym = asym;
    return *this;
  }
  B& hum(Hum h, float level) {
    d.p.hum = h;
    d.p.humLevel = level;
    return *this;
  }
  B& hiss(float h) {
    d.p.hiss = h;
    return *this;
  }
  B& spk(float fs, float q, float high, float highQ, int order = 2) {
    d.p.spkFs = fs;
    d.p.spkQ = q;
    d.p.spkHigh = high;
    d.p.spkHighQ = highQ;
    d.p.spkOrder = order;
    return *this;
  }
  B& peak(float hz, float db, float q) {
    if (d.p.peakCount < dsp::kMaxPeaks) d.p.peaks[d.p.peakCount++] = {hz, db, q};
    return *this;
  }
  B& box(float ms, float fb, float mix) {
    d.p.boxMs = ms;
    d.p.boxFb = fb;
    d.p.boxMix = mix;
    return *this;
  }
  B& excursion(float e) {
    d.p.excursion = e;
    return *this;
  }
  B& codec(Codec c, float quality) {
    d.p.codec = c;
    d.p.codecQuality = quality;
    return *this;
  }
  B& blend(float misalignMs) {
    d.p.hdBlend = true;
    d.p.blendMisalignMs = misalignMs;
    return *this;
  }
  B& multipath() {
    d.p.multipath = true;
    return *this;
  }
  B& ignition() {
    d.p.ignition = true;
    return *this;
  }
  B& whine() {
    d.p.whine = true;
    return *this;
  }
  B& softMute() {
    d.p.softMute = true;
    return *this;
  }
  B& passthrough() {
    d.p.passthrough = true;
    return *this;
  }
  // HD Radio receiver behavior: seconds to lock after tuning, analog<->digital crossfade time, and how
  // far into a weak signal it holds the digital lock (+) or falls back to analog (-).
  B& hd(float acquireSec, float blendSec, float hold) {
    d.p.hdAcquireSec = acquireSec;
    d.p.hdBlendSec = blendSec;
    d.p.hdHold = hold;
    return *this;
  }
  B& sync() {  // synchronous AM detector
    d.p.syncDetector = true;
    return *this;
  }
  B& nr(float amount) {  // DSP noise reduction
    d.p.dspNr = amount;
    return *this;
  }
  B& hang(float ms) {  // AGC hang time
    d.p.agcHangMs = ms;
    return *this;
  }
  B& tx(float amount) {  // far-end transmitter processing
    d.p.txProcess = amount;
    return *this;
  }
  B& relay(float hiss) {  // heard through an FM transmitter
    d.p.fmRelay = hiss;
    return *this;
  }
};

// ------------------------------------------------------------------------------------------------
// Researched models: a data row's physical facts -> engine settings (see dsp_models.h). The numbers are
// the same kind the hand-voiced radios above use: the facts set the design, the family adds its own
// voicing signature, the model string a variant's small differences, and `voice` any famous trait.

uint32_t fnv1a(const std::string& s, uint32_t h = 2166136261u) {
  for (unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}

// Deterministic dice: a model always gets the same voicing. Never reorder the draws in voiceModel
// (that would change every researched radio's sound); add new ones at the end.
struct Dice {
  uint64_t s;
  explicit Dice(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) {}
  double u() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return double(z >> 11) * (1.0 / 9007199254740992.0);
  }
  float range(double lo, double hi) { return float(lo + (hi - lo) * u()); }
  float sign() { return u() < 0.5 ? -1.0f : 1.0f; }
  float signed_(double lo, double hi) {  // +-[lo, hi]: never close to zero
    const float s = sign();
    return s * range(lo, hi);
  }
};

float clampF(float v, float lo, float hi) { return std::min(hi, std::max(lo, v)); }

void addPeak(dsp::ProfileParams& p, float hz, float db, float q) {
  if (p.peakCount < dsp::kMaxPeaks && std::fabs(db) > 0.05f) p.peaks[p.peakCount++] = {hz, db, q};
}

// A peak that must be heard (a model's famous trait): replaces the mildest one when all four are used.
void forcePeak(dsp::ProfileParams& p, float hz, float db, float q) {
  if (p.peakCount < dsp::kMaxPeaks) {
    p.peaks[p.peakCount++] = {hz, db, q};
    return;
  }
  int k = 0;
  for (int i = 1; i < 4; ++i)
    if (std::fabs(p.peaks[i].db) < std::fabs(p.peaks[k].db)) k = i;
  p.peaks[k] = {hz, db, q};
}

bool parseNum(const std::string& s, float& out) {
  if (s.empty()) return false;
  char* end = nullptr;
  out = std::strtof(s.c_str(), &end);
  return end && *end == '\0' && std::isfinite(out);
}

// `voice`: comma-separated adjustments for a model famous for its sound, applied last.
//   bass+N, mid+N, presence+N, treble+N (dB, may be negative: bass-3)   peak=HZ:DB:Q
//   fs*X (speaker resonance), hi*X (speaker top end), rx*X (receiver bandwidth), q+X (resonance Q)
//   hiss*X, hum*X, static*X, agc*X, drive+X, width=X (stereo, 0..1), room=Kitchen (a Room name)
void applyVoice(dsp::ProfileDef& d, const std::string& voice, std::string* errs) {
  dsp::ProfileParams& p = d.p;
  size_t i = 0;
  while (i < voice.size()) {
    size_t j = voice.find(',', i);
    if (j == std::string::npos) j = voice.size();
    std::string tok = voice.substr(i, j - i);
    i = j + 1;
    tok.erase(std::remove(tok.begin(), tok.end(), ' '), tok.end());
    if (tok.empty()) continue;
    const size_t op = tok.find_first_of("+-*=");
    bool ok = op != std::string::npos && op > 0;
    if (ok) {
      const std::string key = tok.substr(0, op);
      const char o = tok[op];
      const std::string arg = tok.substr(op + (o == '-' || o == '+' ? 0 : 1));
      float v = 0;
      if (key == "room" && o == '=') {
        auto norm = [](std::string x) {
          x.erase(std::remove(x.begin(), x.end(), ' '), x.end());
          for (char& ch : x) ch = char(std::tolower((unsigned char)ch));
          return x;
        };
        ok = false;
        for (int rm = 0; rm < int(Room::Count); ++rm)
          if (norm(arg) == norm(roomName(Room(rm))) || (rm == int(Room::None) && norm(arg) == "none")) {
            d.info.defaultRoom = Room(rm);
            ok = true;
          }
      } else if (key == "peak" && o == '=') {
        float hz = 0, db = 0, q = 0;
        const size_t c1 = arg.find(':'), c2 = c1 == std::string::npos ? c1 : arg.find(':', c1 + 1);
        ok = c2 != std::string::npos && parseNum(arg.substr(0, c1), hz) &&
             parseNum(arg.substr(c1 + 1, c2 - c1 - 1), db) && parseNum(arg.substr(c2 + 1), q) && hz > 20 &&
             hz < 16000 && std::fabs(db) <= 12 && q > 0.2f && q < 8;
        if (ok) forcePeak(p, hz, db, q);
      } else if (!parseNum(arg, v)) {
        ok = false;
      } else if (o == '+' || o == '-') {
        if (key == "bass" && std::fabs(v) <= 10) forcePeak(p, clampF(std::max(p.spkFs, 40.0f) * 1.6f, 60, 250), v, 0.7f);
        else if (key == "mid" && std::fabs(v) <= 10) forcePeak(p, 1000, v, 0.8f);
        else if (key == "presence" && std::fabs(v) <= 10) forcePeak(p, 2800, v, 1.0f);
        else if (key == "treble" && std::fabs(v) <= 10)
          forcePeak(p, clampF((p.spkHigh > 0 ? p.spkHigh : 12000.0f) * 0.7f, 2500, 8000), v, 0.7f);
        else if (key == "drive" && std::fabs(v) <= 1) p.drive = clampF(p.drive + v, 0.5f, 3.0f);
        else if (key == "q" && std::fabs(v) <= 1) p.spkQ = clampF(p.spkQ + v, 0.5f, 2.5f);
        else ok = false;
      } else if (o == '*') {
        if (!(v > 0.1f && v < 10.0f)) ok = false;
        else if (key == "fs") p.spkFs = clampF(p.spkFs * v, 20, 1200);
        else if (key == "hi") p.spkHigh = clampF(p.spkHigh * v, 1500, 18000);
        else if (key == "rx") p.rxHigh = p.rxHigh > 0 ? clampF(p.rxHigh * v, 1500, 18000) : p.rxHigh;
        else if (key == "hiss") p.hiss *= v;
        else if (key == "hum") p.humLevel *= v;
        else if (key == "static") p.staticAmt = clampF(p.staticAmt * v, 0.0f, 3.0f);
        else if (key == "agc") p.agc = clampF(p.agc * v, 0.0f, 0.95f);
        else ok = false;
      } else if (o == '=') {
        if (key == "width" && v >= 0 && v <= 1) p.stereoWidth = d.info.stereo ? v : 0.0f;
        else ok = false;
      }
    }
    if (!ok && errs) *errs += (errs->empty() ? "" : ", ") + tok;
  }
}

}  // namespace

namespace dsp {

std::string shortBrand(const std::string& b) {
  if (b == "General Electric") return "GE";
  if (b.rfind("Radio Shack (", 0) == 0 && b.size() > 14 && b.back() == ')') return b.substr(13, b.size() - 14);
  return b;
}

// A researched model's display name: the short brand and the model, without saying the brand twice
// ("Google Home", not "Google Google Home"; "Electra Bearcat 101"). tools/gen_model_table.py does the same.
static std::string brandAndModel(const std::string& brand, const std::string& model) {
  const std::string b = shortBrand(brand);
  const size_t sp = b.rfind(' ');
  const std::string last = sp == std::string::npos ? b : b.substr(sp + 1);
  bool repeats = !last.empty() && model.size() >= last.size() &&
                 (model.size() == last.size() || !std::isalnum((unsigned char)model[last.size()]));
  for (size_t i = 0; repeats && i < last.size(); ++i)
    repeats = std::tolower((unsigned char)model[i]) == std::tolower((unsigned char)last[i]);
  if (!repeats) return b + " " + model;
  return sp == std::string::npos ? model : b.substr(0, sp) + " " + model;
}

int eraYear(const std::string& era) {
  size_t i = 0;
  while (i < era.size() && !std::isdigit((unsigned char)era[i])) ++i;
  size_t j = i;
  while (j < era.size() && std::isdigit((unsigned char)era[j])) ++j;
  if (j - i != 4) return 0;
  const int y = std::stoi(era.substr(i, 4));
  if (j < era.size() && era[j] == 's') {  // a decade; "1950s-60s" spans two
    const bool span = era.find('s', j + 1) != std::string::npos;
    return y + (span ? 10 : 5);
  }
  return y;
}

int typicalYear(const std::string& t, unsigned bands) {
  if (t == "vintage") return 1946;
  if (t == "transistor") return (bands & bFM) ? 1978 : 1962;  // an AM-only pocket radio is an early one
  if (t == "clock") return 1995;
  if (t == "home") return 1977;
  if (t == "digital") return 2008;
  if (t == "weather") return 2005;
  if (t == "transceiver") return 1990;
  if (t == "modern") return 2017;
  return 1985;  // portable, boombox, car, shortwave
}

const ModelRow* modelRows(size_t& count) {
  count = sizeof(kModelRows) / sizeof(kModelRows[0]) - 1;  // the last row only ends the table
  return kModelRows;
}

ProfileDef voiceModel(const ModelRow& r, std::string* voiceErrors) {
  ProfileDef d;
  RadioProfileInfo& I = d.info;
  ProfileParams& p = d.p;
  // A police scanner is voiced as the kind of receiver it is (a transceiver-type radio on the scanner band).
  const std::string cat = r.type ? r.type : "";
  const std::string t = cat == "scanner" ? "transceiver" : cat;
  const std::string brand = r.brand ? r.brand : "", model = r.model ? r.model : "";
  const std::string family = r.family ? r.family : "";
  const unsigned rx = r.bands, ft = r.features;
  const int year = eraYear(r.era ? r.era : "") > 0 ? eraYear(r.era) : typicalYear(t, rx);
  const bool hifi = (ft & ftHiFi) || (t == "home" && r.cabinet != cabConsole);
  const bool earphone = (ft & ftEarphone) != 0;

  I.id = r.id ? r.id : "";
  I.categoryId = cat;
  I.brand = brand;
  I.model = model;
  I.era = r.era ? r.era : "";
  I.name = (r.name && *r.name) ? r.name : (brand.empty() ? model : brandAndModel(brand, model));
  I.description = r.desc ? r.desc : "";
  d.family = family.empty() ? std::string() : brand + " " + family;
  d.researched = true;
  const bool inFamily = !d.family.empty();

  // ---- the family's signature and this model's small differences (fixed order of draws) ----
  Dice fam(uint64_t(fnv1a(inFamily ? d.family : brand + "|" + model + "|" + I.id)) ^ (uint64_t(r.salt) << 40));
  Dice var(uint64_t(fnv1a(brand + "|" + model + "|" + I.id)) ^ (uint64_t(r.vsalt) << 40));
  const float fsMul = std::exp(fam.range(-0.25, 0.25));
  const float qAdd = fam.range(-0.2, 0.35);
  const float hiMul = std::exp(fam.range(-0.3, 0.2));
  const float hiQ = fam.range(0.55, 1.25);
  const float boxMul = std::exp(fam.range(-0.35, 0.35));
  const float boxMixMul = std::exp(fam.range(-0.3, 0.3));
  const float hissMul = std::exp(fam.range(-0.5, 0.5));
  const float staticMul = std::exp(fam.range(-0.6, 0.6));  // receiver sensitivity: +-5 dB of background
  const float agcMul = std::exp(fam.range(-0.25, 0.25));
  const float driveAdd = fam.range(-0.1, 0.25);
  const float widthAdd = fam.range(-0.2, 0.2);
  const float rxMul = std::exp(fam.range(-0.12, 0.12));
  const float cabHzMul = std::exp(fam.range(-0.3, 0.3));
  const float cabDbAdd = fam.range(-1.5, 1.5);
  constexpr int kSig = 5;
  float sigU[kSig], sigS[kSig], sigA[kSig], sigQ[kSig];  // driver/cabinet peaks or dips
  for (int k = 0; k < kSig; ++k) {
    sigU[k] = float(fam.u());
    sigS[k] = fam.sign();
    sigA[k] = float(fam.u());
    sigQ[k] = fam.range(0.8, 2.4);
  }
  const float hdU1 = float(fam.u()), hdU2 = float(fam.u()), hdU3 = float(fam.u()), hdU4 = float(fam.u());
  const float codecU = float(fam.u());
  // A hi-fi tuner's stereo separation: early multiplex tuners managed about 20 dB, later ones 40.
  const float hifiWidth = clampF((year < 1966 ? 0.8f : year < 1976 ? 0.88f : 0.95f) + fam.range(-0.04, 0.04), 0.7f, 1.0f);
  // Hi-fi speakers' overall voicing: forward and bright, or warm and laid back.
  const float tiltU = float(fam.u()), tiltDb = fam.sign() * fam.range(1.5, 3.0);
  // Hi-fi speakers' cabinet edges and the wall behind them: a faint early reflection.
  const float edgeMs = fam.range(0.3, 1.1), edgeMix = fam.range(0.08, 0.18);
  // A revision's differences: never close to zero, so a family's models always differ a little.
  const float vFs = inFamily ? std::exp(var.signed_(0.03, 0.08)) : 1.0f;
  const float vHi = inFamily ? std::exp(var.signed_(0.04, 0.1)) : 1.0f;
  float vG[kSig] = {0, 0, 0, 0, 0}, vF[kSig] = {1, 1, 1, 1, 1};
  for (int k = 0; k < kSig && inFamily; ++k) {
    vG[k] = var.signed_(0.5, 1.4);
    vF[k] = std::exp(var.signed_(0.04, 0.1));
  }
  const float vHiss = inFamily ? std::exp(var.range(-0.25, 0.25)) : 1.0f;

  // ---- circuit, power, band ----
  int circ = r.circuit;
  if (circ == ckTypical) circ = year < 1956 ? ckTube : year < 1972 ? ckTransistor : ckIC;
  if (hifi && circ == ckTransistor) circ = ckIC;  // a hi-fi receiver's transistor amplifier is clean
  int pw = r.power;
  if (pw == pwTypical) {
    if (t == "car") pw = pwCar;
    else if (t == "clock" || t == "home" || t == "digital" || (t == "vintage" && circ == ckTube)) pw = pwMains;
    else if (t == "transistor") pw = pwBattery;
    else if (t == "transceiver") pw = ((rx & bNFM) && !(rx & (bSSB | bCB))) ? pwBattery : pwMains;
    else if (t == "modern") pw = (rx & bBT) ? pwBattery : pwMains;
    else pw = pwMainsBattery;
  }
  const bool battery = pw == pwBattery || pw == pwMainsBattery || pw == pwCrank;
  const bool mains = pw == pwMains || pw == pwMainsBattery;

  Band band;
  if (t == "weather" && (rx & bWX)) band = Band::Weather;
  else if (cat == "scanner") band = Band::Scanner;
  else if (t == "transceiver")
    band = (rx & bSSB) ? Band::SSB : (rx & bCB) ? Band::CB : (rx & bScan) ? Band::Scanner : (rx & bNFM) ? Band::TwoWayFM
         : (rx & bFM) ? Band::FMMono : Band::AM;
  else if (t == "shortwave")
    band = (rx & bSW) ? Band::Shortwave : (rx & bLW) ? Band::Longwave : (rx & bFM) ? Band::FMMono : Band::AM;
  else if (rx & bHD) band = Band::HD;
  else if (t == "digital" || t == "modern")
    band = (rx & bDAB) ? Band::DAB : (rx & bSat) ? Band::Satellite
         : ((rx & bFM) && !(rx & (bNet | bBT))) ? (r.stereo ? Band::FM : Band::FMMono) : Band::Direct;
  else if (rx & bFM) band = r.stereo ? Band::FM : Band::FMMono;
  else if (!(rx & (bAM | bLW | bSW)) && (rx & bWX)) band = Band::Weather;
  else band = Band::AM;
  I.band = band;
  const bool stereoBand = band == Band::FM || band == Band::HD || band == Band::DAB || band == Band::Satellite ||
                          band == Band::Direct;
  I.stereo = r.stereo && stereoBand;
  I.batteryPowered = battery;

  // ---- speaker and cabinet ----
  float dIn = r.speakerIn;
  if (!(dIn > 0)) {
    if (hifi) dIn = year < 1965 ? 12.0f : year < 1985 ? 10.0f : 6.5f;
    else if (t == "car") dIn = year < 1975 ? 5.25f : 6.0f;
    else if (t == "boombox") dIn = 5.0f;
    else if (t == "clock") dIn = 3.0f;
    else if (t == "transistor") dIn = 2.25f;
    else if (t == "weather") dIn = 2.5f;
    else if (t == "vintage") dIn = 5.0f;
    else if (t == "portable") dIn = 4.0f;
    else if (t == "digital") dIn = 3.5f;
    else if (t == "shortwave") dIn = 3.0f;
    else if (t == "transceiver") dIn = pw == pwBattery ? 1.5f : 3.5f;
    else if (t == "modern") dIn = 2.0f;
    else dIn = 3.0f;
  }
  dIn = clampF(dIn, 0.5f, 18.0f);
  int cab = r.cabinet < cabCount ? int(r.cabinet) : int(cabTypical);
  if (cab == cabTypical) {
    if (hifi) cab = cabWood;
    else if (t == "car") cab = cabDashboard;
    else if (t == "vintage") cab = year < 1945 ? cabWood : cabBakelite;
    else if (t == "modern") cab = (rx & bBT) ? cabRubber : cabFabric;
    else cab = cabPlastic;
  }
  if (earphone) {
    p.spkFs = 40.0f * fsMul * vFs;
    p.spkQ = 0.8f;
    p.spkHigh = clampF(14000.0f * hiMul * vHi, 9000, 16000);
    p.spkHighQ = clampF(hiQ, 0.6f, 1.1f);
  } else if (circ == ckCrystal) {
    p.spkFs = 380.0f * fsMul * vFs;  // high-impedance headphones
    p.spkQ = 1.0f;
    p.spkHigh = 2800.0f * hiMul * vHi;
    p.spkHighQ = 0.8f;
  } else {
    static const float kCabFs[cabCount] = {1.0f, 1.15f, 0.95f, 1.05f, 1.1f, 1.0f, 1.1f, 1.0f, 1.0f, 0.85f};
    // Hi-fi: the speakers it is heard through, from small bookshelf to large floor-standing.
    float fsHz = 900.0f / std::pow(dIn, 1.15f) * kCabFs[cab] * fsMul * (hifi ? fsMul * fsMul : 1.0f) * vFs;
    if (ft & ftPorted) fsHz *= 0.8f;
    if (r.speakers >= 2 && !r.stereo) fsHz *= 0.93f;  // more cone area
    p.spkFs = clampF(fsHz, 25.0f, 900.0f);
    const float q = dIn <= 2.5f ? 1.5f : dIn <= 4.0f ? 1.3f : dIn <= 6.5f ? 1.15f : 0.95f;
    p.spkQ = clampF(q + qAdd, 0.7f, 2.0f);
    p.spkOrder = (ft & ftPorted) ? 4 : 2;
    // Hi-fi: how far up the speakers reach where the listener sits, from an early full-range cone to a
    // modern dome tweeter; speakers with tweeters reach the top.
    const float top = (hifi && r.tweeters) ? 16000.0f
                    : hifi ? (year < 1965 ? 11000.0f : year < 1980 ? 13500.0f : 15000.0f) * hiMul
                    : r.tweeters ? 15000.0f : 13500.0f / std::pow(dIn, 0.35f);
    p.spkHigh = clampF(top * hiMul * vHi, 2500.0f, 16000.0f);
    p.spkHighQ = hiQ;
  }

  // ---- receiver bandwidth ----
  switch (band) {
    case Band::AM:
    case Band::Longwave:
    case Band::Shortwave: {
      float w = r.amKHz > 0 ? r.amKHz * 1000.0f
              : t == "shortwave" ? (circ == ckDSP ? 4500.0f : 4200.0f)
              : circ == ckTube ? (year < 1940 ? 4500.0f : 3500.0f)
              : circ == ckTransistor ? 3400.0f
              : circ == ckDSP ? 4000.0f
              : t == "car" ? 4000.0f : 3200.0f;
      if (ft & ftNarrowAm) w = std::min(w, 2600.0f);
      p.rxHigh = clampF(w * (r.amKHz > 0 ? 1.0f : rxMul), 1800.0f, 7000.0f);
      p.rxOrder = (circ == ckDSP || t == "shortwave") ? 8 : circ == ckIC ? 6 : 4;
      p.rxLow = clampF(p.spkFs * 0.6f, 60.0f, 300.0f);
      break;
    }
    case Band::FM:
    case Band::FMMono:
      p.rxLow = hifi ? 20.0f : clampF(p.spkFs * 0.5f, 30.0f, 200.0f);
      p.rxHigh = (hifi || r.tweeters) ? 15000.0f
               : circ == ckTube ? 10000.0f
               : I.stereo ? 14000.0f : clampF((dIn <= 3.0f ? 7500.0f : 10000.0f) * rxMul, 6000.0f, 12000.0f);
      p.rxOrder = (I.stereo || hifi) ? 2 : 4;
      break;
    case Band::Weather:
    case Band::Scanner:
    case Band::TwoWayFM:
      p.rxLow = 300.0f;
      p.rxHigh = clampF(3000.0f * rxMul, 2500.0f, 3500.0f);
      p.rxOrder = 6;
      break;
    case Band::SSB:
      p.rxLow = 300.0f;
      p.rxHigh = r.amKHz > 0 ? clampF(r.amKHz * 1000.0f, 1800.0f, 4000.0f) : clampF(2700.0f * rxMul, 2300.0f, 3100.0f);
      p.rxOrder = 8;
      break;
    case Band::CB:
      p.rxLow = 300.0f;
      p.rxHigh = clampF(2800.0f * rxMul, 2400.0f, 3300.0f);
      p.rxOrder = 6;
      break;
    case Band::HD:
      p.rxLow = clampF(p.spkFs * 0.5f, 30.0f, 120.0f);
      p.rxHigh = 15000.0f;
      p.rxOrder = 2;
      break;
    case Band::DAB:
    case Band::Satellite:
      p.rxLow = clampF(p.spkFs * 0.5f, 30.0f, 120.0f);
      p.rxOrder = 2;
      break;
    case Band::Direct:
      break;
  }

  // ---- AGC ----
  float agc;
  switch (band) {
    case Band::AM:
    case Band::Longwave: agc = t == "transistor" ? 0.6f : circ == ckTube ? 0.45f : 0.5f; break;
    case Band::Shortwave: agc = 0.55f; break;
    case Band::FM:
    case Band::FMMono: agc = hifi ? 0.0f : 0.2f; break;
    case Band::Weather: agc = 0.45f; break;
    case Band::Scanner:
    case Band::TwoWayFM:
    case Band::CB: agc = 0.6f; break;
    case Band::SSB: agc = 0.7f; break;
    case Band::Direct: agc = t == "modern" ? ((rx & bBT) ? 0.55f : 0.7f) : 0.15f; break;
    default: agc = 0.15f; break;
  }
  if (r.agc == 0) agc = 0.0f;
  else if (r.agc == 1) agc *= 0.6f;
  else if (r.agc == 2) agc = std::min(0.85f, agc * 1.35f + 0.1f);
  p.agc = clampF(agc * agcMul, 0.0f, 0.9f);
  p.agcAttackMs = band == Band::Direct ? 3.0f : 10.0f;
  p.agcReleaseMs = band == Band::Direct ? 200.0f : 300.0f;
  if (band == Band::SSB || (ft & ftHangAgc)) p.agcHangMs = 150.0f;

  // ---- amplifier, hum, hiss ----
  float hiss = 0.0f;
  switch (circ) {
    case ckCrystal:
      p.amp = Amp::Crystal;
      break;
    case ckTube:
      p.amp = Amp::Tube;
      p.drive = 1.15f + driveAdd + (dIn <= 4.0f ? 0.15f : 0.0f);
      p.headroom = (battery && !mains) ? 0.75f : 0.95f;
      p.asym = 0.1f;
      hiss = 0.0016f;
      break;
    case ckTransistor:
      p.amp = Amp::Transistor;
      p.drive = 1.25f + driveAdd + (dIn <= 3.0f ? 0.15f : 0.0f);
      p.headroom = (battery && !mains) ? 0.75f : 0.9f;
      p.crossover = year < 1965 ? 0.025f : year < 1975 ? 0.015f : 0.008f;
      hiss = year < 1965 ? 0.0025f : 0.0018f;
      break;
    case ckDSP:
      p.amp = Amp::IC;
      p.drive = 1.05f + driveAdd;
      p.headroom = 0.9f;
      p.softMute = true;
      hiss = 0.0009f;
      break;
    default:  // IC
      p.amp = hifi ? Amp::Clean : Amp::IC;
      p.drive = hifi ? 1.0f : 1.1f + driveAdd + (dIn <= 3.0f ? 0.1f : 0.0f);
      p.headroom = hifi ? 1.0f : (battery && !mains) ? 0.8f : 0.9f;
      hiss = hifi ? 0.0006f : 0.0012f;
      break;
  }
  // Researched audio power: a few hundred milliwatts run out of headroom on peaks, several watts do not.
  if (r.watts > 0 && !hifi && circ != ckCrystal)
    p.headroom = clampF(0.84f + 0.06f * std::log2(r.watts), 0.65f, 0.97f);
  const bool analog = band != Band::Direct && band != Band::DAB && band != Band::Satellite;
  p.hiss = analog ? hiss * hissMul * vHiss : 0.0f;
  p.staticAmt = clampF((circ == ckDSP ? 0.85f : 1.0f) * staticMul, 0.3f, 2.0f);
  if (circ == ckTube && pw == pwCar) {
    p.hum = Hum::Vibrator;
    p.humLevel = 0.005f;
  } else if (circ == ckTube && mains) {
    p.hum = (year < 1960 && !hifi) ? Hum::ACDC : Hum::TubeFullWave;
    p.humLevel = dIn < 5.0f ? 0.004f : 0.003f;
  } else if ((ft & ftClockMotor) || (t == "clock" && mains && year < 1980)) {
    p.hum = Hum::ClockMotor;
    p.humLevel = 0.002f;
  } else if (hifi && mains) {
    p.hum = Hum::Transformer;
    p.humLevel = 0.0003f;
  } else if (t == "clock" && mains) {
    p.hum = Hum::Transformer;
    p.humLevel = 0.0012f;
  }

  // ---- cabinet reflections and resonance, the family's signature peaks, features ----
  if (!earphone && circ != ckCrystal && !hifi) {
    struct CabShape {
      float msPerInch, fb, mix, peakHz, peakDb, peakQ;
    };
    static const CabShape kCab[cabCount] = {
        {0.30f, 0.35f, 0.22f, 600, 2.5f, 1.3f},   // typical
        {0.25f, 0.45f, 0.28f, 750, 3.0f, 1.4f},   // plastic: boxy
        {0.40f, 0.30f, 0.20f, 200, 3.0f, 1.1f},   // wood: warm
        {0.35f, 0.40f, 0.30f, 450, 3.0f, 1.3f},   // Bakelite: hard and boxy
        {0.30f, 0.50f, 0.30f, 1500, 3.0f, 2.0f},  // metal: ringing
        {0.35f, 0.35f, 0.22f, 380, 2.0f, 1.2f},   // leather-covered portable
        {0.25f, 0.40f, 0.25f, 850, 2.5f, 1.4f},   // rubber-armored
        {0.25f, 0.25f, 0.15f, 500, 1.5f, 1.0f},   // fabric-covered
        {0.30f, 0.15f, 0.25f, 2000, 2.5f, 1.4f},  // car dashboard: reflections off the glass
        {0.50f, 0.30f, 0.18f, 130, 4.0f, 1.0f},   // console cabinet
    };
    const CabShape& c = kCab[cab];
    p.boxMs = clampF(c.msPerInch * dIn * boxMul, 0.3f, 3.5f);
    p.boxFb = c.fb;
    p.boxMix = clampF(c.mix * boxMixMul, 0.05f, 0.4f);
    addPeak(p, c.peakHz * cabHzMul, clampF(c.peakDb + cabDbAdd, 0.5f, 5.5f), c.peakQ);
  } else if (hifi && !earphone) {
    p.boxMs = edgeMs;
    p.boxFb = 0.1f;
    p.boxMix = edgeMix;
  }
  {
    // Driver/cabinet peaks or dips where the radio plays: one low-mid, one upper-mid and two (hi-fi: three)
    // milder ones anywhere; how strong depends on the kind. A hi-fi receiver is wide and flat, so the
    // speakers it is heard through tell one from another: firmer peaks, plus the speakers' overall voicing
    // (bright or warm) and their edge reflection.
    const float gMax = hifi ? 6.0f : (t == "home" || t == "digital") ? 5.0f : (t == "car" || t == "boombox") ? 5.5f : 6.0f;
    const float gMin = hifi ? 3.5f : 2.0f;
    float top = p.spkHigh;
    if (p.rxHigh > 0) top = std::min(top, p.rxHigh);
    const float lo = clampF(std::max(p.spkFs * 1.8f, 120.0f), 100.0f, 2000.0f);
    const float hi = clampF(std::min(top * 0.75f, 7500.0f), lo * 2.5f, 9000.0f);
    const float mid = std::sqrt(lo * hi);
    const float from[kSig] = {lo, mid, lo, lo, lo}, to[kSig] = {mid, hi, hi, hi, hi};
    for (int k = 0; k < (hifi ? 5 : 4); ++k) {
      const float g = (k < 2 ? gMin + (gMax - gMin) * sigA[k] : 1.0f + (0.6f * gMax - 1.0f) * sigA[k]) * sigS[k];
      const float hz = from[k] * std::pow(to[k] / from[k], sigU[k]) * vF[k];
      addPeak(p, hz, g + (g > 0 ? vG[k] : -vG[k]), sigQ[k]);
    }
    if (hifi) addPeak(p, 2500.0f * std::pow(3.2f, tiltU), tiltDb, 0.5f);
  }
  if (ft & ftBassBoost) forcePeak(p, clampF(p.spkFs * 1.3f, 50.0f, 150.0f), 5.0f, 1.0f);
  if (!earphone && !hifi) p.excursion = dIn <= 2.5f ? 0.45f : dIn <= 3.5f ? 0.3f : 0.0f;
  if (ft & ftSync) p.syncDetector = true;
  if (ft & ftDspNr) p.dspNr = 0.5f;
  if (ft & ftSoftMute) p.softMute = true;

  // ---- stereo width, room, reception ----
  if (I.stereo) {
    const float w = earphone ? 1.0f
                  : hifi ? hifiWidth
                  : cab == cabConsole ? 0.7f
                  : t == "car" ? 0.85f
                  : t == "boombox" ? 0.6f
                  : t == "clock" || t == "modern" ? 0.3f
                  : 0.45f;
    p.stereoWidth = (earphone || hifi) ? w : clampF(w + widthAdd + (r.speakers >= 4 ? 0.1f : 0.0f), 0.15f, 1.0f);
  } else {
    p.stereoWidth = 0.0f;
  }
  Room room;
  if (earphone || (ft & ftHandheld)) room = Room::None;
  else if (t == "car") room = Room::Car;
  else if (t == "clock") room = Room::Bedroom;
  else if (t == "home") room = Room::LivingRoom;
  else if (t == "vintage") room = (battery && !mains) ? Room::None : Room::LivingRoom;
  else if (t == "boombox") room = Room::LivingRoom;
  else if (t == "weather" || t == "portable") room = Room::Kitchen;
  else if (t == "transistor") room = dIn <= 2.5f ? Room::None : Room::Bedroom;
  else if (t == "shortwave") room = Room::None;
  else if (t == "transceiver") room = pw == pwBattery ? Room::Outdoors : Room::None;
  else if (t == "digital") room = battery ? Room::Kitchen : Room::LivingRoom;
  else if (t == "modern") room = (rx & bBT) ? Room::Outdoors : Room::Kitchen;
  else room = Room::LivingRoom;
  I.defaultRoom = room;
  p.fragility = (t == "transistor" || (pw == pwBattery && dIn <= 2.5f)) ? 0.1f : 0.0f;
  if (t == "car") {
    if (band == Band::FM || band == Band::FMMono || band == Band::HD) p.multipath = true;
    if (band == Band::AM && year < 1980) p.ignition = true;
  }
  switch (band) {
    case Band::CB: p.txProcess = 0.5f; break;
    case Band::TwoWayFM: p.txProcess = 0.45f; break;
    case Band::SSB: p.txProcess = 0.3f; break;
    default: break;
  }

  // ---- digital reception ----
  switch (band) {
    case Band::HD:
      p.codec = Codec::HD1;
      p.codecQuality = 0.75f + 0.12f * codecU;
      p.hdBlend = true;
      p.blendMisalignMs = 30.0f + 90.0f * hdU1;
      p.hdAcquireSec = 3.5f + 2.5f * hdU2;
      p.hdBlendSec = 0.1f + 0.5f * hdU3;
      p.hdHold = -0.1f + 0.25f * hdU4;
      break;
    case Band::DAB:
      p.codec = year >= 2008 ? Codec::DABPlus : Codec::DABMP2;
      p.codecQuality = 0.45f + 0.1f * codecU;
      break;
    case Band::Satellite:
      p.codec = Codec::Satellite;
      p.codecQuality = 0.35f + 0.1f * codecU;
      break;
    case Band::Direct:
      if (rx & bBT) {
        p.codec = Codec::Bluetooth;
        p.codecQuality = 0.7f + 0.05f * codecU;
      }
      break;
    default:
      break;
  }

  if (r.voice && *r.voice) applyVoice(d, r.voice, voiceErrors);
  return d;
}

}  // namespace dsp

namespace {

std::vector<ProfileDef> buildCatalog() {
  std::vector<ProfileDef> v;
  v.reserve(160);
  auto add = [&v](const B& b) { v.push_back(b.d); };
  const Band AM = Band::AM, FM = Band::FM, FMM = Band::FMMono;

  // ---------------- Original ----------------
  add(B("original", "original", "Original Stream", "", Band::Direct, true, false, Room::None,
        "The station exactly as it is sent, with no radio sound added.")
          .passthrough());

  // ---------------- Crystal and tube radios ----------------
  add(B("crystal-set-1922", "vintage", "Crystal Set with Headphones", "1922", AM, false, false, Room::None,
        "A homemade crystal set with no batteries and no amplifier, heard through old headphones. Faint, thin "
        "and crackly, the way the first listeners heard radio.")
          .rx(0, 4500, 2)
          .reception(1.8f, 1.3f)
          .amp(Amp::Crystal, 1.0f, 1.0f)
          .spk(380, 1.0f, 2800, 1.2f)
          .peak(1000, 4.0f, 1.5f)
          .peak(2200, 3.0f, 2.0f));
  add(B("atwater-kent-55", "vintage", "Atwater Kent Model 55", "1929", AM, false, false, Room::LivingRoom,
        "Modeled on the Atwater Kent Model 55 of 1929, from radio's first boom years. Its early speaker has a "
        "pinched, horn-like midrange and light bass, and stations swell and fade more than on later sets.")
          .make("Atwater Kent", "Model 55")
          .rx(60, 5000, 4)
          .agc(0.1f, 30, 600)
          .reception(1.1f, 1.2f)
          .amp(Amp::Tube, 1.0f, 1.1f, 0, 0.05f)
          .hum(Hum::TubeFullWave, 0.005f)
          .hiss(0.002f)
          .spk(110, 1.3f, 4000, 1.0f)
          .peak(400, 3.0f, 1.4f)
          .peak(1800, 4.0f, 1.6f)
          .peak(3200, -3.0f, 1.2f)
          .box(1.6f, 0.35f, 0.25f));
  add(B("philco-90", "vintage", "Philco 90 Cathedral", "1931", AM, false, false, Room::LivingRoom,
        "Modeled on the Philco Model 90, the best-known cathedral radio of the early 1930s. Deeper and rounder "
        "than most cathedral sets, with a warm, woody low end and soft treble.")
          .make("Philco", "Model 90")
          .rx(50, 4000, 6)
          .agc(0.45f, 30, 600)
          .amp(Amp::Tube, 1.15f, 1.0f, 0, 0.12f)
          .hum(Hum::TubeFullWave, 0.0035f)
          .hiss(0.0015f)
          .spk(75, 1.1f, 4600, 0.8f)
          .peak(150, 5.0f, 1.2f)
          .peak(700, 2.0f, 1.0f)
          .peak(2400, 3.0f, 1.5f)
          .box(2.6f, 0.38f, 0.25f));
  add(B("cathedral-1932", "vintage", "Cathedral Table Radio", "1932", AM, false, false, Room::LivingRoom,
        "A wooden arched-top table radio from the Depression years. Warm and boxy, with a soft tube glow, a "
        "gentle hum and the narrow sound of 1930s AM.")
          .rx(70, 3500, 6)
          .agc(0.5f, 30, 600)
          .amp(Amp::Tube, 1.2f, 1.0f, 0, 0.15f)
          .hum(Hum::TubeFullWave, 0.004f)
          .hiss(0.0015f)
          .spk(85, 0.9f, 4200, 0.8f)
          .peak(250, 4.5f, 1.6f)
          .peak(1200, 2.0f, 1.2f)
          .peak(600, -2.0f, 1.0f)
          .box(2.2f, 0.35f, 0.25f));
  add(B("console-1938", "vintage", "Floor Console Radio", "1938", AM, false, false, Room::LivingRoom,
        "A big floor-standing radio cabinet with a 12-inch speaker, the centerpiece of a 1930s living room. "
        "Deep, rich and roomy for AM.")
          .rx(40, 4500, 6)
          .agc(0.5f, 30, 600)
          .amp(Amp::Tube, 1.1f, 1.0f, 0, 0.12f)
          .hum(Hum::TubeFullWave, 0.0025f)
          .hiss(0.001f)
          .spk(55, 1.1f, 5000, 0.7f)
          .peak(110, 5.0f, 1.3f)
          .peak(350, 1.5f, 1.0f)
          .peak(2500, -2.0f, 1.0f)
          .box(3.5f, 0.3f, 0.2f));
  add(B("emerson-catalin", "vintage", "Emerson Catalin Tabletop Radio", "1940s", AM, false, false, Room::Bedroom,
        "Modeled on a 1940s Emerson table radio in a colorful Catalin plastic case. Small, bright and boxy, with "
        "AC/DC hum and a hard ring from the plastic cabinet.")
          .make("Emerson", "Catalin Tabletop Radio")
          .rx(170, 3300, 4)
          .agc(0.4f, 20, 400)
          .amp(Amp::Tube, 1.5f, 0.85f, 0, 0.22f)
          .hum(Hum::ACDC, 0.005f)
          .hiss(0.002f)
          .spk(220, 1.5f, 3600, 1.2f)
          .peak(1300, 5.0f, 1.8f)
          .peak(2600, 3.0f, 2.2f)
          .peak(500, -1.5f, 1.0f)
          .box(0.7f, 0.5f, 0.3f));
  add(B("rca-victor-tabletop", "vintage", "RCA Victor Tabletop Radio", "1940s", AM, false, false, Room::LivingRoom,
        "Modeled on a 1940s RCA Victor tabletop radio in a wooden cabinet. Mellower than the plastic sets, with "
        "soft highs and a warm midrange made for the evening news and the big bands.")
          .make("RCA Victor", "Tabletop Radio")
          .rx(120, 3000, 4)
          .agc(0.45f, 25, 500)
          .amp(Amp::Tube, 1.3f, 0.9f, 0, 0.18f)
          .hum(Hum::ACDC, 0.004f)
          .hiss(0.0015f)
          .spk(130, 1.2f, 3300, 0.9f)
          .peak(400, 4.0f, 1.2f)
          .peak(900, 2.0f, 1.2f)
          .peak(2200, -2.0f, 1.2f)
          .box(1.6f, 0.4f, 0.28f));
  add(B("bakelite-1948", "vintage", "Bakelite \"All American Five\" Table Radio", "1948", AM, false, false,
        Room::Kitchen,
        "The classic five-tube kitchen radio in a brown plastic case. Honky and narrow, with a little hum, and "
        "it breaks up when you turn it up.")
          .rx(150, 3000, 4)
          .agc(0.4f, 20, 400)
          .amp(Amp::Tube, 1.6f, 0.85f, 0, 0.25f)
          .hum(Hum::ACDC, 0.006f)
          .hiss(0.002f)
          .spk(180, 1.3f, 3400, 1.1f)
          .peak(900, 6.0f, 2.0f)
          .peak(2000, 2.0f, 2.5f)
          .peak(400, -1.5f, 1.0f)
          .box(1.0f, 0.4f, 0.3f));
  add(B("tube-portable-1950", "vintage", "Tube Portable", "1950", AM, false, true, Room::None,
        "A battery-powered tube portable in a leatherette case. Thin and modest, with little headroom.")
          .rx(160, 3200, 4)
          .agc(0.4f, 20, 400)
          .amp(Amp::Tube, 1.4f, 0.7f, 0, 0.2f)
          .hiss(0.002f)
          .spk(170, 1.2f, 3600, 0.9f)
          .peak(800, 4.0f, 1.6f)
          .peak(1700, 2.0f, 2.0f)
          .box(1.4f, 0.35f, 0.25f));
  add(B("grundig-majestic", "vintage", "Grundig Majestic Radio with FM", "1950s", FMM, false, false,
        Room::LivingRoom,
        "Modeled on a 1950s Grundig Majestic, a German tube radio with FM. Extra treble speakers give FM a broad, "
        "sparkling sound that American table radios of the time didn't have.")
          .make("Grundig", "Majestic Radio with FM")
          .rx(40, 12000, 4)
          .agc(0.2f, 20, 400)
          .amp(Amp::Tube, 1.1f, 1.0f, 0, 0.1f)
          .hum(Hum::TubeFullWave, 0.0015f)
          .hiss(0.001f)
          .spk(110, 1.1f, 12000, 0.7f)
          .peak(200, 3.0f, 1.0f)
          .peak(1500, -2.5f, 1.2f)
          .peak(7000, 5.0f, 0.9f)
          .box(2.8f, 0.3f, 0.2f));
  add(B("tube-fm-1956", "vintage", "AM/FM Tube Table Radio", "1956", FMM, false, false, Room::LivingRoom,
        "A walnut table radio with an oval speaker and one of the first FM tuners. Warm, smooth and full for "
        "its day.")
          .rx(60, 9000, 4)
          .agc(0.2f, 20, 400)
          .amp(Amp::Tube, 1.1f, 1.0f, 0, 0.12f)
          .hum(Hum::TubeFullWave, 0.002f)
          .hiss(0.001f)
          .spk(90, 0.9f, 8500, 0.7f)
          .peak(200, 3.0f, 1.2f)
          .peak(3000, 2.0f, 1.5f)
          .peak(6000, -3.0f, 1.0f)
          .box(2.5f, 0.3f, 0.2f));

  // ---------------- Pocket and transistor radios ----------------
  add(B("regency-tr1", "transistor", "Regency TR-1", "1954", AM, false, true, Room::None,
        "Modeled on the Regency TR-1 of 1954, the first transistor radio on the market. Four transistors and a "
        "tiny speaker make it thin, strained and hissy, and it breaks up when pushed.")
          .make("Regency", "TR-1")
          .rx(400, 2600, 4)
          .agc(0.5f, 10, 250)
          .reception(1.3f, 1.1f, 0.1f)
          .amp(Amp::Tube, 1.8f, 0.5f, 0, 0.3f)
          .hiss(0.004f)
          .spk(550, 1.8f, 3000, 1.3f)
          .peak(950, 6.0f, 1.5f)
          .peak(1900, 3.0f, 2.0f)
          .box(0.5f, 0.45f, 0.3f)
          .excursion(0.6f));
  add(B("pocket-1957", "transistor", "6-Transistor Pocket Radio", "1957", AM, false, true, Room::None,
        "The first pocket transistor radios: a tiny 2-inch speaker and a 9-volt battery. Thin, buzzy and harsh "
        "when loud.")
          .rx(300, 3200, 4)
          .agc(0.6f, 10, 250)
          .amp(Amp::Transistor, 1.5f, 0.65f, 0.03f)
          .hiss(0.003f)
          .spk(450, 1.6f, 3800, 1.2f)
          .peak(1100, 5.0f, 1.8f)
          .peak(2600, 4.0f, 2.2f)
          .box(0.6f, 0.45f, 0.3f)
          .excursion(0.5f));
  add(B("sony-tr610", "transistor", "Sony TR-610", "1958", AM, false, true, Room::None,
        "Modeled on the Sony TR-610 of 1958, one of the pocket radios that made Sony's name. Crisper and cleaner "
        "than the early American sets, with a bright little speaker that favors voices.")
          .make("Sony", "TR-610")
          .rx(300, 3400, 4)
          .agc(0.6f, 10, 250)
          .amp(Amp::Transistor, 1.3f, 0.75f, 0.025f)
          .hiss(0.0025f)
          .spk(420, 1.4f, 4200, 1.0f)
          .peak(800, -2.0f, 1.2f)
          .peak(1800, 5.0f, 1.4f)
          .peak(3400, 3.5f, 2.0f)
          .box(0.6f, 0.4f, 0.28f)
          .excursion(0.45f));
  add(B("zenith-royal-500", "transistor", "Zenith Royal 500", "1950s–60s", AM, false, true, Room::None,
        "Modeled on Zenith's Royal 500, a larger, well-built pocket radio. It pulls stations in cleanly and "
        "sounds fuller and less shrill than most pocket sets of its day.")
          .make("Zenith", "Royal 500")
          .rx(220, 3800, 4)
          .agc(0.6f, 10, 300)
          .reception(0.9f, 1.0f)
          .amp(Amp::Transistor, 1.2f, 0.85f, 0.02f)
          .hiss(0.002f)
          .spk(300, 1.2f, 4500, 0.9f)
          .peak(700, 3.0f, 1.3f)
          .peak(1700, 3.5f, 1.6f)
          .box(0.9f, 0.4f, 0.25f)
          .excursion(0.35f));
  add(B("earphone-1961", "transistor", "Transistor with Single Earphone", "1961", AM, false, true, Room::None,
        "A transistor radio heard through its single plastic earphone. Narrow, close and private.")
          .rx(400, 3200, 4)
          .agc(0.6f, 10, 250)
          .amp(Amp::Transistor, 1.2f, 0.8f, 0.02f)
          .hiss(0.003f)
          .spk(600, 1.0f, 3000, 1.6f)
          .peak(1800, 6.0f, 3.0f)
          .peak(900, 2.0f, 1.5f));
  add(B("ge-pocket-am", "transistor", "GE Pocket AM Radio", "1960s", AM, false, true, Room::Bedroom,
        "Modeled on a 1960s General Electric pocket AM radio. A cheap, shrill little set with a buzzy speaker, "
        "the kind kids took to bed for the ballgame or the top 40.")
          .make("General Electric", "Pocket AM Radio")
          .rx(320, 3000, 4)
          .agc(0.65f, 8, 200)
          .amp(Amp::Transistor, 1.6f, 0.6f, 0.04f)
          .hiss(0.003f)
          .spk(500, 1.5f, 3600, 1.1f)
          .peak(1000, 4.0f, 1.4f)
          .peak(2000, 5.0f, 1.8f)
          .box(0.5f, 0.45f, 0.3f)
          .excursion(0.55f));
  add(B("table-transistor-1966", "transistor", "AM/FM Transistor Table Radio", "1966", FMM, false, true,
        Room::Kitchen, "A plastic AM/FM table radio with a 4-inch speaker. Bright and a little honky.")
          .rx(120, 7000, 4)
          .agc(0.3f, 10, 300)
          .amp(Amp::Transistor, 1.2f, 0.9f, 0.015f)
          .hiss(0.0015f)
          .spk(200, 1.2f, 7000, 0.8f)
          .peak(1200, 4.0f, 1.5f)
          .peak(3500, 2.0f, 2.0f)
          .box(1.2f, 0.35f, 0.22f));
  add(B("ballgame-1971", "transistor", "Ballgame AM Portable", "1971", AM, false, true, Room::Outdoors,
        "The portable you took to the ballpark or the porch, tuned to an AM station at night. Static, fading "
        "and a small speaker.")
          .rx(280, 3500, 4)
          .agc(0.7f, 8, 200)
          .reception(1.3f, 1.4f)
          .amp(Amp::Transistor, 1.4f, 0.75f, 0.02f)
          .hiss(0.0025f)
          .spk(300, 1.4f, 4000, 1.0f)
          .peak(1400, 4.0f, 1.6f)
          .peak(700, 2.0f, 1.4f)
          .box(0.8f, 0.4f, 0.25f));
  add(B("panasonic-panapet", "transistor", "Panasonic Panapet R-70", "1970s", AM, false, true, Room::Bedroom,
        "Modeled on the Panasonic Panapet R-70, the round ball radio on a chain. The hollow ball gives AM a "
        "cupped, hollow tone with a bump in the middle.")
          .make("Panasonic", "Panapet R-70")
          .rx(250, 3500, 4)
          .agc(0.6f, 10, 250)
          .amp(Amp::Transistor, 1.3f, 0.75f, 0.025f)
          .hiss(0.0025f)
          .spk(380, 1.4f, 3800, 1.0f)
          .peak(650, 5.0f, 2.5f)
          .peak(1500, -2.0f, 1.2f)
          .peak(2400, 3.0f, 1.8f)
          .box(0.9f, 0.55f, 0.35f)
          .excursion(0.4f));
  add(B("multiband-1976", "transistor", "Multi-Band Portable (AM/FM/Shortwave/Air)", "1976", FMM, false, true,
        Room::LivingRoom,
        "A large portable with AM, FM, shortwave and aircraft bands and a 5-inch speaker. Surprisingly full "
        "for a portable.")
          .rx(80, 8000, 4)
          .agc(0.25f, 10, 300)
          .amp(Amp::Transistor, 1.1f, 1.0f, 0.008f)
          .hiss(0.0015f)
          .spk(120, 1.0f, 7500, 0.75f)
          .peak(250, 2.5f, 1.2f)
          .peak(2500, 2.0f, 1.5f)
          .box(2.0f, 0.3f, 0.2f));
  add(B("pocket-stereo-1984", "transistor", "Pocket AM/FM Stereo with Earbuds", "1984", FM, true, true,
        Room::None, "A pocket AM/FM stereo with cheap foam earbuds. Full stereo, little bass, a bit of hiss.")
          .rx(30, 15000, 2)
          .agc(0.1f, 10, 300)
          .reception(1.3f, 1.0f)
          .amp(Amp::IC, 1.0f, 0.9f)
          .hiss(0.002f)
          .spk(150, 0.8f, 12000, 0.7f)
          .peak(3500, 6.0f, 1.8f)
          .peak(5000, 4.0f, 3.0f)
          .peak(800, -2.0f, 1.0f));
  add(B("realistic-pocket-amfm", "transistor", "Realistic Pocket AM/FM Radio", "1980s", FMM, false, true,
        Room::None,
        "Modeled on a 1980s Realistic pocket AM/FM radio from Radio Shack. FM is brighter and wider than the old "
        "AM pocket sets, through a small, honky speaker.")
          .make("Radio Shack (Realistic)", "Pocket AM/FM Radio")
          .rx(250, 7000, 4)
          .agc(0.3f, 10, 300)
          .amp(Amp::IC, 1.2f, 0.8f)
          .hiss(0.002f)
          .spk(420, 1.4f, 6500, 1.0f)
          .peak(1200, 4.0f, 1.4f)
          .peak(3000, 3.0f, 1.8f)
          .peak(5000, -2.0f, 1.5f)
          .box(0.6f, 0.45f, 0.28f)
          .excursion(0.4f));
  add(B("sony-srf39fp", "transistor", "Sony SRF-39FP Walkman", "1990s", AM, false, true, Room::None,
        "Modeled on Sony's SRF-39FP, a tiny earphone-only Walkman radio that AM listeners prized. It pulls "
        "distant AM stations in clearly and quietly, heard close up through earbuds.")
          .make("Sony", "SRF-39FP")
          .rx(150, 4200, 6)
          .agc(0.6f, 10, 300)
          .reception(0.75f, 0.9f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0012f)
          .spk(90, 0.8f, 9000, 0.7f)
          .peak(150, 2.5f, 1.0f)
          .peak(1000, -1.5f, 1.0f)
          .peak(2800, 4.0f, 1.4f));
  add(B("sony-srf59", "transistor", "Sony SRF-59 Walkman", "2000s", FM, true, true, Room::None,
        "Modeled on Sony's SRF-59, an inexpensive earphone-only AM/FM Walkman. FM stereo through earbuds: close, "
        "bright and full, with a little hiss on weaker stations.")
          .make("Sony", "SRF-59")
          .rx(30, 15000, 2)
          .agc(0.1f, 10, 300)
          .reception(1.1f, 1.0f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0015f)
          .spk(70, 0.8f, 14000, 0.7f)
          .peak(100, 3.0f, 0.9f)
          .peak(2700, 5.0f, 1.6f)
          .peak(6500, 2.0f, 2.0f));
  add(B("panasonic-rf-p50", "transistor", "Panasonic RF-P50", "2010s", AM, false, true, Room::None,
        "Modeled on Panasonic's RF-P50, a simple pocket AM/FM radio with its own speaker. Clearer and quieter "
        "than the old transistor sets, but still small, thin and nasal.")
          .make("Panasonic", "RF-P50")
          .rx(250, 3600, 4)
          .agc(0.6f, 10, 300)
          .reception(0.85f, 1.0f)
          .amp(Amp::IC, 1.1f, 0.85f)
          .hiss(0.0015f)
          .spk(400, 1.2f, 5000, 0.8f)
          .peak(600, -3.0f, 1.2f)
          .peak(1200, 5.0f, 1.2f)
          .peak(3000, 2.0f, 1.5f)
          .box(0.6f, 0.4f, 0.25f)
          .excursion(0.35f));

  // ---------------- Clock radios ----------------
  add(B("ge-clock-radio", "clock", "GE Alarm Clock Radio", "1970s", AM, false, false, Room::Bedroom,
        "Modeled on a 1970s General Electric clock radio with a motor-driven clock face. Warm, muffled AM with "
        "the faint hum of the clock motor underneath.")
          .make("General Electric", "Alarm Clock Radio")
          .rx(200, 3400, 4)
          .agc(0.5f, 10, 300)
          .amp(Amp::Transistor, 1.2f, 0.85f, 0.015f)
          .hum(Hum::ClockMotor, 0.003f)
          .hiss(0.0015f)
          .spk(250, 1.2f, 3600, 0.8f)
          .peak(500, 4.0f, 1.2f)
          .peak(1300, 2.0f, 1.5f)
          .peak(2600, -2.0f, 1.5f)
          .box(1.2f, 0.4f, 0.28f));
  add(B("flip-clock-1972", "clock", "Flip-Number Clock Radio", "1972", FMM, false, false, Room::Bedroom,
        "A wood-grain clock radio whose numbers flip over each minute. Small speaker, mono FM and a faint hum "
        "from the clock motor.")
          .rx(150, 6000, 4)
          .agc(0.2f, 10, 300)
          .amp(Amp::Transistor, 1.2f, 0.85f, 0.012f)
          .hum(Hum::ClockMotor, 0.0025f)
          .hiss(0.0015f)
          .spk(250, 1.3f, 6000, 0.9f)
          .peak(800, 3.5f, 1.5f)
          .peak(2200, 3.0f, 2.0f)
          .box(1.1f, 0.4f, 0.28f));
  add(B("panasonic-flip-clock", "clock", "Panasonic Flip-Number Clock Radio", "1970s", FMM, false, false,
        Room::Bedroom,
        "Modeled on a 1970s Panasonic flip-number clock radio. Smoother and fuller than other flip clocks, with "
        "clear FM voices and the soft whir of the clock motor.")
          .make("Panasonic", "Flip-Number Clock Radio")
          .rx(110, 8000, 4)
          .agc(0.2f, 10, 300)
          .amp(Amp::Transistor, 1.1f, 0.9f, 0.01f)
          .hum(Hum::ClockMotor, 0.0018f)
          .hiss(0.0012f)
          .spk(180, 1.1f, 8000, 0.8f)
          .peak(300, 3.5f, 1.0f)
          .peak(1800, 3.0f, 1.6f)
          .peak(5000, 3.0f, 1.8f)
          .box(1.3f, 0.35f, 0.22f));
  add(B("realistic-chronomatic", "clock", "Realistic Chronomatic Clock Radio", "1980s", FMM, false, false,
        Room::Bedroom,
        "Modeled on a 1980s Realistic Chronomatic clock radio from Radio Shack. Boxy and nasal, with a faint "
        "transformer hum under the music.")
          .make("Radio Shack (Realistic)", "Chronomatic Clock Radio")
          .rx(180, 6000, 4)
          .agc(0.25f, 10, 300)
          .amp(Amp::IC, 1.3f, 0.75f)
          .hum(Hum::Transformer, 0.002f)
          .hiss(0.0018f)
          .spk(280, 1.4f, 6000, 1.0f)
          .peak(450, 3.0f, 1.4f)
          .peak(1100, -2.0f, 1.2f)
          .peak(2600, 4.5f, 1.6f)
          .box(0.8f, 0.45f, 0.3f)
          .excursion(0.35f));
  add(B("led-clock-1985", "clock", "Red LED Clock Radio", "1985", FMM, false, false, Room::Bedroom,
        "A thin plastic clock radio with glowing red numbers. Small and buzzy, and it distorts when turned up.")
          .rx(200, 6500, 4)
          .agc(0.2f, 10, 300)
          .amp(Amp::IC, 1.4f, 0.7f)
          .hum(Hum::Transformer, 0.003f)
          .hiss(0.002f)
          .spk(320, 1.5f, 6500, 1.0f)
          .peak(1300, 5.0f, 1.8f)
          .peak(3000, 3.0f, 2.5f)
          .box(0.7f, 0.45f, 0.3f)
          .excursion(0.4f));
  add(B("sony-dream-machine", "clock", "Sony Dream Machine Clock Radio", "1980s–90s", FMM, false, false,
        Room::Bedroom,
        "Modeled on a Sony Dream Machine clock radio. Rounder and more polished than most bedside radios, with a "
        "gentle low end and smooth, clear voices.")
          .make("Sony", "Dream Machine")
          .rx(100, 9000, 4)
          .agc(0.25f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.9f)
          .hiss(0.001f)
          .spk(230, 1.25f, 8500, 0.8f)
          .peak(280, 3.0f, 1.1f)
          .peak(900, -1.5f, 1.0f)
          .peak(3500, 3.0f, 1.5f)
          .peak(7000, 1.5f, 1.5f)
          .box(1.2f, 0.35f, 0.22f));
  add(B("dual-alarm-1996", "clock", "Dual-Alarm Clock Radio", "1996", FMM, false, false, Room::Bedroom,
        "A 1990s bedside clock radio with two alarms and a 3-inch speaker. Plain, clear mono.")
          .rx(150, 7500, 4)
          .agc(0.2f, 10, 300)
          .amp(Amp::IC, 1.1f, 0.9f)
          .hum(Hum::Transformer, 0.0012f)
          .hiss(0.0012f)
          .spk(220, 1.2f, 7500, 0.8f)
          .peak(1000, 3.0f, 1.4f)
          .peak(2800, 2.0f, 2.0f)
          .box(1.0f, 0.35f, 0.22f));
  add(B("cd-clock-2002", "clock", "CD Clock Radio", "2002", FM, true, false, Room::Bedroom,
        "A clock radio with a CD player and two small speakers close together. Narrow stereo with a little "
        "extra bass.")
          .rx(80, 12000, 2)
          .width(0.3f)
          .agc(0.25f, 10, 300)
          .amp(Amp::IC, 1.1f, 0.9f)
          .hiss(0.001f)
          .spk(260, 1.3f, 9000, 0.8f)
          .peak(300, 4.0f, 1.2f)
          .peak(1600, 2.5f, 1.5f)
          .peak(4000, 2.0f, 2.0f)
          .box(0.8f, 0.35f, 0.2f));
  add(B("emerson-smartset", "clock", "Emerson SmartSet Clock Radio", "2000s", FMM, false, false, Room::Bedroom,
        "Modeled on an Emerson SmartSet, the clock radio that sets its own time. Thin and plasticky, with a small "
        "speaker that honks in the lower midrange.")
          .make("Emerson", "SmartSet Clock Radio")
          .rx(200, 8000, 2)
          .agc(0.3f, 10, 300)
          .amp(Amp::IC, 1.2f, 0.8f)
          .hiss(0.0012f)
          .spk(380, 1.6f, 6500, 1.1f)
          .peak(750, 5.0f, 1.6f)
          .peak(1600, -2.0f, 1.4f)
          .peak(3800, 3.5f, 1.6f)
          .box(0.6f, 0.45f, 0.3f)
          .excursion(0.45f));
  add(B("ihome-dock-clock", "clock", "iHome Dock Clock Radio", "2008", FM, true, false, Room::Bedroom,
        "Modeled on a late-2000s iHome clock radio with a dock for an iPod. Two small speakers give a narrow "
        "stereo spread, a pumped-up bass bump and a hard, compressed edge.")
          .make("iHome", "Dock Clock Radio")
          .rx(60, 14000, 2)
          .width(0.35f)
          .agc(0.4f, 5, 200)
          .amp(Amp::IC, 1.2f, 0.85f)
          .hiss(0.001f)
          .spk(160, 1.5f, 12000, 0.8f)
          .peak(190, 5.0f, 1.2f)
          .peak(1200, -2.0f, 1.0f)
          .peak(3800, 3.0f, 1.4f)
          .box(0.8f, 0.35f, 0.22f)
          .excursion(0.35f));
  add(B("hotel-clock-2008", "clock", "Hotel Nightstand Clock Radio", "2008", FMM, false, false, Room::Bedroom,
        "The clock radio on a hotel nightstand. Boxy and mid-heavy.")
          .rx(120, 9000, 2)
          .agc(0.3f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.85f)
          .hiss(0.001f)
          .spk(210, 1.3f, 8000, 0.8f)
          .peak(600, 5.0f, 1.6f)
          .peak(2400, 2.0f, 2.0f)
          .box(1.3f, 0.45f, 0.3f));
  add(B("projection-clock-2012", "clock", "Projection Clock Radio", "2012", FMM, false, false, Room::Bedroom,
        "A clock radio that projects the time on the ceiling, with a very small speaker. Light and tinny.")
          .rx(200, 9000, 2)
          .agc(0.3f, 10, 300)
          .amp(Amp::IC, 1.2f, 0.75f)
          .hiss(0.0015f)
          .spk(500, 1.5f, 7000, 1.0f)
          .peak(1500, 4.0f, 1.6f)
          .peak(3500, 3.0f, 2.5f)
          .box(0.5f, 0.4f, 0.25f)
          .excursion(0.5f));
  add(B("sunrise-lamp-2020", "clock", "Sunrise Alarm Lamp Radio", "2020", FMM, false, false, Room::Bedroom,
        "A wake-up lamp with a radio speaker inside its plastic dome. Hollow and soft.")
          .rx(150, 10000, 2)
          .agc(0.3f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.9f)
          .hiss(0.001f)
          .spk(350, 1.3f, 8000, 0.9f)
          .peak(700, 6.0f, 2.0f)
          .peak(1400, -3.0f, 1.5f)
          .peak(3200, 2.0f, 2.0f)
          .box(1.6f, 0.55f, 0.35f));

  // ---------------- Portable and tabletop radios ----------------
  add(B("realistic-patrolman", "portable", "Realistic Patrolman Multiband Portable", "1970s", AM, false, true,
        Room::Garage,
        "Modeled on a 1970s Realistic Patrolman, Radio Shack's multiband portable with a police band. Its roomy "
        "speaker gives AM a fuller, rounder sound than a pocket set.")
          .make("Radio Shack (Realistic)", "Patrolman Multiband Portable")
          .rx(150, 4200, 4)
          .agc(0.5f, 10, 300)
          .amp(Amp::Transistor, 1.2f, 0.85f, 0.015f)
          .hiss(0.002f)
          .spk(160, 1.1f, 5000, 0.8f)
          .peak(400, 3.0f, 1.2f)
          .peak(1300, 2.5f, 1.4f)
          .peak(3000, 2.0f, 1.8f)
          .box(1.5f, 0.35f, 0.22f));
  add(B("ge-superadio", "portable", "GE Superadio", "1980s", AM, false, true, Room::LivingRoom,
        "Modeled on the GE Superadio, the portable AM listeners prized for pulling in distant stations. A woofer "
        "and a tweeter give AM an unusually wide, full sound.")
          .make("General Electric", "Superadio")
          .rx(60, 6500, 4)
          .agc(0.5f, 10, 400)
          .reception(0.7f, 0.9f)
          .amp(Amp::Transistor, 1.1f, 1.0f, 0.008f)
          .hiss(0.0015f)
          .spk(80, 1.0f, 9000, 0.75f)
          .peak(120, 3.0f, 1.0f)
          .peak(700, -1.0f, 1.0f)
          .peak(3500, 2.0f, 1.4f)
          .box(2.0f, 0.3f, 0.2f));
  add(B("personal-stereo-1990", "portable", "Personal Cassette Player with FM", "1990", FM, true, true,
        Room::None,
        "A personal cassette player with an FM tuner and foam headphones. Full stereo with a bass bump and "
        "some hiss.")
          .rx(20, 15000, 2)
          .agc(0.1f, 10, 300)
          .reception(1.2f, 1.0f)
          .amp(Amp::IC, 1.0f, 0.9f)
          .hiss(0.002f)
          .spk(60, 0.8f, 15000, 0.7f)
          .peak(120, 4.0f, 0.9f)
          .peak(2000, -4.0f, 1.2f)
          .peak(6000, 3.0f, 1.5f));
  add(B("bose-wave-radio", "portable", "Bose Wave Radio", "1990s", FM, true, false, Room::Bedroom,
        "Modeled on the Bose Wave Radio. A folded waveguide inside the small box gives it deep, boomy bass for "
        "its size, with soft, polished treble.")
          .make("Bose", "Wave Radio")
          .rx(40, 13000, 2)
          .width(0.35f)
          .agc(0.2f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0008f)
          .spk(70, 1.2f, 12000, 0.75f, 4)
          .peak(100, 6.0f, 1.0f)
          .peak(400, -2.0f, 1.0f)
          .peak(2500, 1.5f, 1.2f)
          .peak(8000, -2.0f, 1.0f)
          .box(2.2f, 0.3f, 0.15f));
  add(B("sports-radio-1995", "portable", "Rugged Sports Radio", "1995", FMM, false, true, Room::Outdoors,
        "A rugged, water-resistant radio with a rubber-sealed speaker. Muffled and sturdy.")
          .rx(200, 6000, 4)
          .agc(0.25f, 10, 300)
          .amp(Amp::IC, 1.1f, 0.85f)
          .hiss(0.0012f)
          .spk(300, 1.3f, 4500, 0.9f)
          .peak(700, 4.0f, 1.4f)
          .peak(2000, -3.0f, 1.2f)
          .box(1.2f, 0.4f, 0.25f));
  add(B("tivoli-model-one", "portable", "Tivoli Audio Model One", "2000s", FMM, false, false, Room::Kitchen,
        "Modeled on the Tivoli Audio Model One, a small wooden mono table radio. Warm and rounded, with more bass "
        "than its size suggests and a smooth, unfussy top.")
          .make("Tivoli Audio", "Model One")
          .rx(60, 11000, 2)
          .agc(0.15f, 10, 300)
          .amp(Amp::Clean, 1.0f, 1.0f)
          .hiss(0.0007f)
          .spk(85, 1.05f, 10000, 0.7f)
          .peak(160, 4.0f, 1.1f)
          .peak(1200, -1.5f, 1.0f)
          .peak(5000, 1.0f, 1.2f)
          .box(1.3f, 0.3f, 0.18f));
  add(B("shower-radio", "portable", "Shower Radio", "2000s", FMM, false, true, Room::Bathroom,
        "A small waterproof radio hanging in the shower, with a tiny speaker echoing off the tiles.")
          .rx(350, 7000, 4)
          .agc(0.35f, 10, 300)
          .amp(Amp::IC, 1.3f, 0.75f)
          .hiss(0.0015f)
          .spk(500, 1.5f, 6000, 1.1f)
          .peak(1600, 5.0f, 1.6f)
          .peak(3500, 2.0f, 2.0f)
          .box(0.5f, 0.45f, 0.3f)
          .excursion(0.4f));
  add(B("kitchen-undercab-2004", "portable", "Under-Cabinet Kitchen Radio", "2004", FM, true, false,
        Room::Kitchen, "A radio mounted under the kitchen cabinets, with two small speakers aimed at the counter.")
          .rx(100, 11000, 2)
          .width(0.4f)
          .agc(0.25f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.9f)
          .hiss(0.001f)
          .spk(250, 1.2f, 9000, 0.8f)
          .peak(400, 3.0f, 1.2f)
          .peak(2500, 2.0f, 1.5f)
          .box(0.9f, 0.0f, 0.45f));
  add(B("sangean-wr11", "portable", "Sangean WR-11 Wood Table Radio", "2000s", FMM, false, false,
        Room::LivingRoom,
        "Modeled on the Sangean WR-11, a wooden AM/FM table radio. Its wooden cabinet gives a deep, resonant "
        "bass and a bright, open voice.")
          .make("Sangean", "WR-11")
          .rx(50, 10000, 2)
          .agc(0.15f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0008f)
          .spk(75, 1.0f, 9500, 0.7f)
          .peak(90, 4.0f, 1.2f)
          .peak(300, -2.0f, 1.0f)
          .peak(2000, 2.0f, 1.2f)
          .peak(7000, 1.0f, 1.2f)
          .box(1.8f, 0.35f, 0.2f));
  add(B("wood-tabletop-modern", "portable", "Modern Wooden Tabletop Radio", "2010s", FMM, false, false,
        Room::LivingRoom, "A modern wooden table radio with one full-range speaker. Warm, smooth and simple.")
          .rx(40, 12000, 2)
          .agc(0.1f, 10, 300)
          .amp(Amp::Clean, 1.0f, 1.0f)
          .hiss(0.0006f)
          .spk(90, 1.1f, 9000, 0.7f, 4)
          .peak(120, 4.0f, 1.2f)
          .peak(600, 2.0f, 0.9f)
          .peak(3000, -2.0f, 1.0f)
          .box(1.4f, 0.25f, 0.15f));
  add(B("ccrane-ccradio-2e", "portable", "C. Crane CCRadio-2E", "2010s", AM, false, true, Room::Kitchen,
        "Modeled on the C. Crane CCRadio-2E, a portable built for long-distance AM talk radio. Voices come "
        "through clear and forward, over less static than most radios let through.")
          .make("C. Crane", "CCRadio-2E")
          .rx(100, 5200, 6)
          .agc(0.6f, 10, 400)
          .reception(0.65f, 0.9f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0012f)
          .spk(120, 1.1f, 6500, 0.8f)
          .peak(220, 2.5f, 1.0f)
          .peak(1500, 3.0f, 1.2f)
          .peak(3500, -1.0f, 1.2f)
          .box(1.5f, 0.35f, 0.22f));
  add(B("jobsite-2016", "portable", "Jobsite Radio", "2016", FM, true, true, Room::Garage,
        "A rugged jobsite radio in a roll cage. Loud, midrange-heavy and squeezed by its limiter.")
          .rx(70, 12000, 2)
          .width(0.5f)
          .agc(0.6f, 3, 120)
          .amp(Amp::IC, 1.4f, 0.85f)
          .hiss(0.001f)
          .spk(110, 1.1f, 11000, 0.7f)
          .peak(1500, 4.0f, 0.9f)
          .peak(3000, 3.0f, 1.2f)
          .peak(250, -2.0f, 1.0f)
          .box(1.5f, 0.35f, 0.2f));

  // ---------------- Boomboxes ----------------
  add(B("boombox-1983", "boombox", "Dual-Cassette Boombox", "1983", FM, true, true, Room::LivingRoom,
        "A dual-cassette boombox with two woofers and two tweeters. Punchy, with boosted bass and narrow "
        "stereo.")
          .rx(40, 12500, 2)
          .width(0.5f)
          .agc(0.15f, 10, 300)
          .amp(Amp::IC, 1.1f, 0.9f)
          .hiss(0.0012f)
          .spk(90, 1.1f, 12000, 0.7f)
          .peak(100, 4.0f, 0.9f)
          .peak(3500, 2.0f, 1.2f)
          .peak(8000, 3.0f, 1.0f)
          .box(1.8f, 0.3f, 0.15f));
  add(B("jvc-rc-m90", "boombox", "JVC RC-M90", "1983", FM, true, true, Room::Outdoors,
        "Modeled on the JVC RC-M90, one of the biggest and best-loved boomboxes of the 1980s. Punchy bass, a "
        "forward midrange, crisp highs and a wide stereo spread.")
          .make("JVC", "RC-M90")
          .rx(30, 15000, 2)
          .width(0.7f)
          .agc(0.12f, 10, 300)
          .amp(Amp::IC, 1.15f, 0.9f)
          .hiss(0.0012f)
          .spk(55, 1.2f, 15000, 0.7f)
          .peak(90, 4.0f, 0.9f)
          .peak(250, -1.5f, 1.0f)
          .peak(1500, 2.5f, 1.0f)
          .peak(5000, 3.0f, 1.2f)
          .box(2.0f, 0.3f, 0.15f));
  add(B("sharp-gf-777", "boombox", "Sharp GF-777", "1983", FM, true, true, Room::Outdoors,
        "Modeled on the Sharp GF-777, the huge 1980s boombox built around heavy bass. Deep and booming, made to "
        "be played loud outside.")
          .make("Sharp", "GF-777")
          .rx(25, 14000, 2)
          .width(0.75f)
          .agc(0.12f, 10, 300)
          .amp(Amp::IC, 1.35f, 0.8f)
          .hiss(0.0012f)
          .spk(40, 1.3f, 9000, 0.7f)
          .peak(60, 7.0f, 1.0f)
          .peak(200, 3.0f, 1.0f)
          .peak(1500, -1.0f, 1.0f)
          .peak(4000, 2.0f, 1.0f)
          .box(2.4f, 0.3f, 0.15f));
  add(B("conion-boombox", "boombox", "Conion Boombox", "1980s", FM, true, true, Room::Garage,
        "Modeled on a Conion boombox from the early hip-hop years. Bright and aggressive, with a hard-hitting "
        "midrange that cuts through a noisy room.")
          .make("Conion", "Boombox")
          .rx(40, 13000, 2)
          .width(0.6f)
          .agc(0.2f, 10, 300)
          .amp(Amp::IC, 1.3f, 0.8f)
          .hiss(0.0014f)
          .spk(85, 1.2f, 12500, 0.75f)
          .peak(110, 4.0f, 1.0f)
          .peak(700, 2.5f, 1.2f)
          .peak(4500, 3.5f, 1.2f)
          .box(1.6f, 0.3f, 0.18f));
  add(B("lasonic-boombox", "boombox", "Lasonic Boombox", "1980s", FM, true, true, Room::LivingRoom,
        "Modeled on a giant 1980s Lasonic boombox from the hip-hop era. A big scooped sound: booming bass and "
        "sizzling highs with the middle pulled back.")
          .make("Lasonic", "Boombox")
          .rx(30, 15000, 2)
          .width(0.65f)
          .agc(0.15f, 10, 300)
          .amp(Amp::IC, 1.25f, 0.85f)
          .hiss(0.0012f)
          .spk(50, 1.2f, 15000, 0.7f)
          .peak(55, 7.0f, 0.9f)
          .peak(600, -5.0f, 0.7f)
          .peak(10000, 6.0f, 0.8f)
          .box(2.0f, 0.3f, 0.15f));
  add(B("big-boombox-1986", "boombox", "Big Shoulder Boombox", "1986", FM, true, true, Room::Outdoors,
        "A big shoulder-carried boombox with large woofers and a smile-shaped equalizer. Deep bass and "
        "sparkle; it breaks up when pushed.")
          .rx(30, 14000, 2)
          .width(0.6f)
          .agc(0.15f, 10, 300)
          .amp(Amp::IC, 1.3f, 0.8f)
          .hiss(0.0012f)
          .spk(60, 1.1f, 15000, 0.7f)
          .peak(70, 5.0f, 0.9f)
          .peak(1000, -3.0f, 0.8f)
          .peak(12000, 4.0f, 0.9f)
          .box(2.2f, 0.3f, 0.15f));
  add(B("sony-boombox", "boombox", "Sony Boombox", "1980s", FM, true, true, Room::Bedroom,
        "Modeled on a 1980s Sony boombox. Balanced and refined rather than loud, with an even tone and a moderate "
        "stereo spread.")
          .make("Sony", "Boombox")
          .rx(40, 14000, 2)
          .width(0.45f)
          .agc(0.15f, 10, 300)
          .amp(Amp::IC, 1.05f, 0.95f)
          .hiss(0.001f)
          .spk(100, 1.0f, 14000, 0.7f)
          .peak(150, 2.0f, 1.0f)
          .peak(2000, 2.5f, 1.0f)
          .peak(6000, 3.0f, 1.0f)
          .box(1.6f, 0.3f, 0.15f));

  // ---------------- Weather radios ----------------
  add(B("realistic-weatheradio", "weather", "Realistic Weatheradio", "1990s", Band::Weather, false, true,
        Room::Bedroom,
        "Modeled on a 1990s Realistic Weatheradio from Radio Shack. A narrow, boxy forecast voice from a small "
        "plastic case, with a little more body than a handheld.")
          .make("Radio Shack (Realistic)", "Weatheradio")
          .rx(280, 3200, 6)
          .agc(0.4f, 10, 300)
          .amp(Amp::IC, 1.2f, 0.85f)
          .hiss(0.002f)
          .spk(380, 1.3f, 3800, 1.0f)
          .peak(800, 4.0f, 1.4f)
          .peak(2000, 4.0f, 1.8f)
          .box(0.8f, 0.45f, 0.28f));
  add(B("noaa-desktop", "weather", "NOAA Weather Radio (desktop)", "2000s", Band::Weather, false, true,
        Room::Kitchen,
        "A desktop weather radio tuned to a NOAA weather station. Narrow voice-band sound from a small "
        "speaker, with hiss and squelch when the signal is weak.")
          .rx(300, 3000, 6)
          .agc(0.4f, 10, 300)
          .amp(Amp::IC, 1.2f, 0.85f)
          .hiss(0.002f)
          .spk(400, 1.4f, 3500, 1.0f)
          .peak(1000, 5.0f, 1.6f)
          .peak(2300, 3.0f, 2.0f)
          .box(0.7f, 0.4f, 0.25f));
  add(B("midland-wr120", "weather", "Midland WR-120", "2000s", Band::Weather, false, true, Room::Kitchen,
        "Modeled on the Midland WR-120, a popular weather alert radio. Its small speaker is tuned for the "
        "forecast voice: tight, bright and a little hard.")
          .make("Midland", "WR-120")
          .rx(350, 3600, 6)
          .agc(0.5f, 10, 300)
          .amp(Amp::IC, 1.25f, 0.8f)
          .hiss(0.0018f)
          .spk(500, 1.4f, 4200, 1.1f)
          .peak(700, -2.5f, 1.2f)
          .peak(1500, 4.5f, 1.4f)
          .peak(3000, 3.0f, 1.6f)
          .box(0.6f, 0.45f, 0.28f));
  add(B("noaa-handheld", "weather", "Handheld Weather Radio", "2010s", Band::Weather, false, true, Room::None,
        "A small handheld weather radio. Even narrower and hissier than the desktop kind.")
          .rx(450, 3000, 6)
          .agc(0.5f, 10, 300)
          .reception(1.5f, 1.0f)
          .amp(Amp::IC, 1.3f, 0.75f)
          .hiss(0.003f)
          .spk(550, 1.6f, 3200, 1.2f)
          .peak(1300, 6.0f, 1.8f)
          .peak(2600, 3.0f, 2.5f)
          .box(0.45f, 0.45f, 0.3f));
  add(B("crank-emergency", "weather", "Hand-Crank Emergency Radio", "2010s", FMM, false, true, Room::Outdoors,
        "A hand-crank emergency radio with a tiny speaker in a plastic case. Thin and small.")
          .rx(350, 5000, 4)
          .agc(0.4f, 10, 300)
          .amp(Amp::IC, 1.3f, 0.7f)
          .hiss(0.002f)
          .spk(450, 1.5f, 5000, 1.0f)
          .peak(1200, 5.0f, 1.6f)
          .peak(2800, 3.0f, 2.2f)
          .box(0.6f, 0.45f, 0.3f)
          .excursion(0.5f));
  add(B("sangean-weather-alert", "weather", "Sangean Weather Alert Radio", "2010s", Band::Weather, false, true,
        Room::LivingRoom,
        "Modeled on a 2010s Sangean weather alert radio with a larger speaker. Fuller and calmer than most "
        "weather radios, so the forecast is easy to listen to for a long time.")
          .make("Sangean", "Weather Alert Radio")
          .rx(250, 3600, 6)
          .agc(0.4f, 10, 300)
          .amp(Amp::IC, 1.05f, 0.95f)
          .hiss(0.0012f)
          .spk(220, 1.15f, 4200, 0.9f)
          .peak(450, 2.5f, 1.2f)
          .peak(1600, 3.0f, 1.4f)
          .box(1.2f, 0.35f, 0.22f));
  add(B("eton-frx3", "weather", "Eton FRX3 Hand-Crank Radio", "2010s", Band::Weather, false, true,
        Room::Outdoors,
        "Modeled on the Eton FRX3, a hand-crank emergency radio with a solar panel. A tiny speaker in a rugged "
        "plastic case: thin, buzzy and shrill when turned up.")
          .make("Eton", "FRX3")
          .rx(400, 3100, 6)
          .agc(0.5f, 10, 300)
          .reception(1.2f, 1.0f, 0.1f)
          .amp(Amp::IC, 1.4f, 0.7f)
          .hiss(0.0025f)
          .spk(450, 1.5f, 3000, 1.1f)
          .peak(800, 4.0f, 1.2f)
          .peak(1600, 3.0f, 1.4f)
          .box(0.45f, 0.45f, 0.3f)
          .excursion(0.5f));

  // ---------------- Car radios ----------------
  add(B("motorola-tube-car", "car", "Motorola Tube Car Radio", "1950s", AM, false, false, Room::Car,
        "Modeled on a 1950s Motorola tube car radio. Its vibrator power supply puts a raspy buzz under the music, "
        "and the engine's ignition clicks come through on weak stations.")
          .make("Motorola", "Tube Car Radio")
          .rx(150, 3500, 4)
          .agc(0.5f, 20, 400)
          .ignition()
          .amp(Amp::Tube, 1.35f, 0.85f, 0, 0.2f)
          .hum(Hum::Vibrator, 0.006f)
          .hiss(0.002f)
          .spk(150, 1.3f, 3800, 1.0f)
          .peak(500, 4.0f, 1.3f)
          .peak(1100, -2.0f, 1.2f)
          .peak(2200, 4.5f, 1.6f)
          .box(1.2f, 0.2f, 0.35f));
  add(B("car-1957", "car", "AM Dashboard Radio", "1957", AM, false, false, Room::Car,
        "A 1950s tube car radio with one speaker in the dashboard aimed at the windshield. AM only, with a "
        "buzz from its power supply and ticks from the engine.")
          .rx(120, 4000, 4)
          .agc(0.5f, 20, 400)
          .ignition()
          .amp(Amp::Tube, 1.3f, 0.85f, 0, 0.18f)
          .hum(Hum::Vibrator, 0.004f)
          .hiss(0.002f)
          .spk(110, 1.2f, 4200, 0.9f)
          .peak(250, 3.0f, 1.2f)
          .peak(1500, 4.0f, 1.5f)
          .peak(3000, 2.0f, 2.0f)
          .box(1.4f, 0.2f, 0.35f));
  add(B("delco-am-dash", "car", "Delco AM Radio (GM Dashboard)", "1960s", AM, false, false, Room::Car,
        "Modeled on a 1960s Delco AM radio in a General Motors dashboard. One dash speaker gives AM a warm, "
        "slightly hollow sound, with ignition noise on weak stations.")
          .make("Delco", "AM Dashboard Radio")
          .rx(120, 5000, 4)
          .agc(0.5f, 10, 300)
          .ignition()
          .amp(Amp::Transistor, 1.2f, 0.85f, 0.015f)
          .hiss(0.0018f)
          .spk(120, 1.15f, 5000, 0.85f)
          .peak(300, 3.0f, 1.2f)
          .peak(1800, 3.5f, 1.4f)
          .peak(3500, -2.0f, 1.3f)
          .box(1.6f, 0.2f, 0.35f));
  add(B("becker-mexico", "car", "Becker Mexico", "1960s", FMM, false, false, Room::Car,
        "Modeled on a 1960s Becker Mexico, the German luxury car radio with automatic station search. Smooth and "
        "clear on FM, fuller and better balanced than American dashboard radios of its day.")
          .make("Becker", "Mexico")
          .rx(80, 10000, 4)
          .agc(0.25f, 10, 300)
          .multipath()
          .amp(Amp::Transistor, 1.05f, 0.95f, 0.008f)
          .hiss(0.0012f)
          .spk(110, 1.0f, 9000, 0.75f)
          .peak(250, 2.0f, 1.0f)
          .peak(1200, 1.5f, 1.2f)
          .peak(3500, 3.0f, 1.4f)
          .box(1.6f, 0.2f, 0.3f));
  add(B("car-1968", "car", "Push-Button AM/FM Car Radio", "1968", FMM, false, false, Room::Car,
        "A push-button AM/FM car radio with a single dashboard speaker. FM flutters when the signal is weak.")
          .rx(100, 8000, 4)
          .agc(0.3f, 10, 300)
          .multipath()
          .amp(Amp::Transistor, 1.2f, 0.85f, 0.01f)
          .hiss(0.0015f)
          .spk(130, 1.2f, 7000, 0.85f)
          .peak(1600, 4.0f, 1.5f)
          .peak(300, 2.0f, 1.2f)
          .box(1.4f, 0.2f, 0.3f));
  add(B("car-1978", "car", "8-Track Car Stereo", "1978", FM, true, false, Room::Car,
        "A car stereo with an 8-track player and four speakers. Warm, with FM flutter and alternator whine "
        "when the signal is weak.")
          .rx(60, 12000, 2)
          .width(0.7f)
          .agc(0.2f, 10, 300)
          .multipath()
          .whine()
          .amp(Amp::IC, 1.1f, 0.9f)
          .hiss(0.0015f)
          .spk(80, 1.0f, 11000, 0.7f)
          .peak(150, 3.0f, 1.0f)
          .peak(2500, 2.0f, 1.2f)
          .box(2.0f, 0.15f, 0.2f));
  add(B("blaupunkt-cassette", "car", "Blaupunkt Cassette Car Stereo", "1980s", FM, true, false, Room::Car,
        "Modeled on a 1980s Blaupunkt cassette car stereo. Crisp, detailed European sound with a tight bass and "
        "a clear presence that stands up to road noise.")
          .make("Blaupunkt", "Cassette Car Stereo")
          .rx(50, 14000, 2)
          .width(0.75f)
          .agc(0.15f, 10, 300)
          .multipath()
          .amp(Amp::IC, 1.05f, 0.95f)
          .hiss(0.0012f)
          .spk(100, 1.1f, 13000, 0.7f)
          .peak(140, 2.5f, 1.0f)
          .peak(700, -2.0f, 1.0f)
          .peak(3200, 5.0f, 1.0f)
          .peak(8000, 2.0f, 1.0f)
          .box(1.6f, 0.15f, 0.15f));
  add(B("car-1992", "car", "Cassette Head Unit with 6x9s", "1992", FM, true, false, Room::Car,
        "A cassette car stereo with 6-by-9 speakers on the rear deck. Punchy bass and bright treble.")
          .rx(40, 14000, 2)
          .width(0.8f)
          .agc(0.15f, 10, 300)
          .multipath()
          .amp(Amp::IC, 1.1f, 0.9f)
          .hiss(0.0012f)
          .spk(55, 1.1f, 13000, 0.7f)
          .peak(60, 6.0f, 1.0f)
          .peak(5000, 4.0f, 1.0f)
          .peak(400, -2.0f, 1.0f)
          .box(1.5f, 0.15f, 0.15f));
  add(B("bose-factory-car", "car", "Bose Factory Car Audio", "1990s", FM, true, false, Room::Car,
        "Modeled on a 1990s factory Bose system in a luxury car. Full and warm, with a strong low end and a "
        "smooth, rolled-off top.")
          .make("Bose", "Factory Car Audio")
          .rx(35, 14000, 2)
          .width(0.8f)
          .agc(0.15f, 10, 300)
          .multipath()
          .amp(Amp::IC, 1.0f, 1.0f)
          .hiss(0.001f)
          .spk(40, 0.9f, 11000, 0.7f)
          .peak(55, 6.0f, 1.0f)
          .peak(250, 3.0f, 1.0f)
          .peak(3000, -3.5f, 0.8f)
          .peak(8000, -3.0f, 1.0f)
          .box(1.5f, 0.12f, 0.12f));
  add(B("pioneer-cd-head", "car", "Pioneer CD Head Unit", "2000s", FM, true, false, Room::Car,
        "Modeled on a 2000s Pioneer aftermarket CD head unit. Loud and punchy with a V-shaped sound: boosted "
        "bass, a dipped middle and sparkly highs.")
          .make("Pioneer", "CD Head Unit")
          .rx(30, 15000, 2)
          .width(0.85f)
          .agc(0.12f, 10, 300)
          .multipath()
          .amp(Amp::IC, 1.15f, 0.9f)
          .hiss(0.001f)
          .spk(60, 0.9f, 15000, 0.7f)
          .peak(120, 4.0f, 1.0f)
          .peak(1000, -3.0f, 0.7f)
          .peak(12000, 6.0f, 0.7f)
          .box(1.5f, 0.12f, 0.12f));
  add(B("car-2008", "car", "Factory CD Car Stereo", "2008", FM, true, false, Room::Car,
        "A factory CD car stereo with six speakers. Clean, with a little cabin boom.")
          .rx(35, 15000, 2)
          .width(0.85f)
          .agc(0.15f, 10, 300)
          .multipath()
          .amp(Amp::IC, 1.0f, 1.0f)
          .hiss(0.001f)
          .spk(60, 0.9f, 12000, 0.7f)
          .peak(85, 3.0f, 1.0f)
          .peak(1200, 4.5f, 0.8f)
          .peak(7000, -4.0f, 1.0f)
          .box(1.6f, 0.1f, 0.12f));
  add(B("car-satellite", "car", "Satellite Radio Car Receiver", "2010s", Band::Satellite, true, false, Room::Car,
        "A satellite radio receiver in a car. Digital, a little swishy in the treble, with brief dropouts "
        "under bridges when the signal is weak.")
          .rx(35, 0, 2)
          .width(0.8f)
          .agc(0.15f, 10, 300)
          .codec(Codec::Satellite, 0.45f)
          .amp(Amp::IC, 1.0f, 1.0f)
          .hiss(0.0005f)
          .spk(50, 0.9f, 15000, 0.7f)
          .peak(70, 4.0f, 1.0f)
          .box(1.6f, 0.1f, 0.12f));
  add(B("kenwood-hd-head", "car", "Kenwood HD Radio Head Unit", "2010s", Band::HD, true, false, Room::Car,
        "Modeled on a 2010s Kenwood aftermarket head unit with HD Radio. Clean and lively, and it locks onto "
        "digital fairly quickly, though weak spots send it back to analog FM.")
          .make("Kenwood", "HD Radio Head Unit")
          .rx(30, 15000, 2)
          .width(0.85f)
          .agc(0.1f, 10, 300)
          .codec(Codec::HD1, 0.82f)
          .blend(60)
          .hd(4.0f, 0.5f, -0.03f)
          .multipath()
          .amp(Amp::IC, 1.05f, 0.95f)
          .hiss(0.0006f)
          .spk(70, 1.1f, 15000, 0.7f)
          .peak(100, 3.0f, 1.0f)
          .peak(400, 3.5f, 1.0f)
          .peak(2000, -3.0f, 1.0f)
          .peak(6000, 3.0f, 1.0f)
          .box(1.5f, 0.1f, 0.1f));
  add(B("car-2022-hd", "car", "Modern Car Dashboard with HD Radio", "2022", Band::HD, true, false, Room::Car,
        "A modern dashboard with HD Radio. Clean digital sound that blends back to FM when the signal fades.")
          .rx(30, 15000, 2)
          .width(0.9f)
          .agc(0.1f, 10, 300)
          .codec(Codec::HD1, 0.85f)
          .blend(0)
          .multipath()
          .amp(Amp::IC, 1.0f, 1.0f)
          .hiss(0.0005f)
          .spk(45, 0.8f, 18000, 0.7f)
          .peak(60, 2.5f, 1.0f)
          .peak(1500, -1.5f, 1.0f)
          .peak(9000, 3.0f, 0.9f)
          .box(1.5f, 0.1f, 0.1f));

  // ---------------- Home stereos and tuners ----------------
  add(B("zenith-console", "home", "Zenith Console Stereo", "1960s", FM, true, false, Room::LivingRoom,
        "Modeled on a 1960s Zenith console stereo, a long wooden cabinet with a speaker at each end. Warm and "
        "full, with a soft treble and a gentle tube hum.")
          .make("Zenith", "Console Stereo")
          .rx(30, 12000, 2)
          .width(0.75f)
          .agc(0.1f, 10, 300)
          .amp(Amp::Tube, 1.15f, 1.0f, 0, 0.12f)
          .hum(Hum::TubeFullWave, 0.002f)
          .hiss(0.001f)
          .spk(60, 1.1f, 7000, 0.8f)
          .peak(110, 4.0f, 1.0f)
          .peak(700, 4.0f, 0.9f)
          .peak(2500, -4.0f, 1.2f)
          .box(3.2f, 0.3f, 0.18f));
  add(B("console-stereo-1965", "home", "Stereo Console", "1965", FM, true, false, Room::LivingRoom,
        "A long wooden stereo console with big woofers and horn tweeters. Warm, wide and furniture-sized.")
          .rx(30, 13000, 2)
          .width(0.6f)
          .agc(0.1f, 10, 300)
          .amp(Amp::Tube, 1.1f, 1.0f, 0, 0.1f)
          .hum(Hum::TubeFullWave, 0.0015f)
          .hiss(0.001f)
          .spk(50, 0.9f, 11000, 0.7f)
          .peak(60, 3.0f, 1.0f)
          .peak(4500, 4.0f, 1.5f)
          .peak(1200, -2.0f, 1.0f)
          .box(3.0f, 0.25f, 0.15f));
  add(B("magnavox-astro-sonic", "home", "Magnavox Astro-Sonic Console Stereo", "1960s", FM, true, false,
        Room::LivingRoom,
        "Modeled on a late-1960s Magnavox Astro-Sonic, one of the first solid-state console stereos. Cleaner and "
        "brighter than the tube consoles, with a wide spread between the cabinet's two ends.")
          .make("Magnavox", "Astro-Sonic Console Stereo")
          .rx(30, 14000, 2)
          .width(0.85f)
          .agc(0.1f, 10, 300)
          .amp(Amp::Transistor, 1.05f, 0.95f, 0.006f)
          .hiss(0.001f)
          .spk(90, 1.4f, 12000, 0.7f)
          .peak(130, 3.0f, 1.0f)
          .peak(2800, 4.0f, 1.0f)
          .peak(8000, -2.0f, 1.0f)
          .box(3.0f, 0.28f, 0.16f));
  add(B("marantz-2270", "home", "Marantz 2270", "1971", FM, true, false, Room::LivingRoom,
        "Modeled on the Marantz 2270 stereo receiver of the early 1970s, heard through big bookshelf speakers. "
        "The classic warm Marantz sound: rich lows, sweet mids and a soft top end.")
          .make("Marantz", "2270")
          .rx(20, 15000, 4)
          .amp(Amp::Clean, 1.0f, 1.0f, 0, 0.04f)
          .hum(Hum::Transformer, 0.0003f)
          .hiss(0.0007f)
          .spk(45, 0.8f, 13000, 0.6f)
          .peak(180, 4.0f, 0.6f)
          .peak(3000, -5.0f, 0.6f)
          .peak(10000, -2.0f, 1.0f));
  add(B("mcintosh-mr78", "home", "McIntosh MR78 FM Tuner", "1970s", FM, true, false, Room::LivingRoom,
        "Modeled on the McIntosh MR78, a famous 1970s FM tuner, playing through a big home system. Quiet, dense "
        "and warm, and it holds weak stations steady with very little hiss.")
          .make("McIntosh", "MR78")
          .rx(15, 15000, 8)
          .reception(0.5f, 1.0f)
          .amp(Amp::Clean, 1.0f, 1.0f, 0, 0.03f)
          .hum(Hum::Transformer, 0.0002f)
          .hiss(0.0004f)
          .spk(28, 0.7f, 15000, 0.65f)
          .peak(60, 3.0f, 0.8f)
          .peak(400, 4.5f, 0.7f)
          .peak(5000, -4.0f, 0.7f)
          .peak(12000, 2.0f, 1.0f));
  add(B("sansui-9090", "home", "Sansui 9090", "1975", FM, true, false, Room::LivingRoom,
        "Modeled on the Sansui 9090, a big mid-1970s stereo receiver, heard through large speakers. Punchy and "
        "forward, with tight bass and bright, detailed highs.")
          .make("Sansui", "9090")
          .rx(20, 15000, 4)
          .amp(Amp::Clean, 1.0f, 1.0f, 0, 0.03f)
          .hum(Hum::Transformer, 0.0003f)
          .hiss(0.0007f)
          .spk(60, 1.0f, 15000, 0.65f)
          .peak(300, -2.0f, 1.0f)
          .peak(1200, 4.0f, 0.8f)
          .peak(4000, 3.0f, 1.0f));
  add(B("receiver-1977", "home", "Silver-Faced Stereo Receiver", "1977", FM, true, false, Room::LivingRoom,
        "A silver-faced stereo receiver with a pair of bookshelf speakers. Warm and rich with gently "
        "softened treble.")
          .rx(25, 14000, 2)
          .amp(Amp::Clean, 1.0f, 1.0f, 0, 0.03f)
          .hum(Hum::Transformer, 0.0004f)
          .hiss(0.0008f)
          .spk(40, 0.8f, 14000, 0.6f)
          .peak(100, 2.5f, 0.8f)
          .peak(250, 1.5f, 0.8f)
          .peak(10000, -3.0f, 0.8f));
  add(B("pioneer-sx1980", "home", "Pioneer SX-1980", "1978", FM, true, false, Room::LivingRoom,
        "Modeled on the Pioneer SX-1980, a famously powerful late-1970s stereo receiver, heard through big floor "
        "speakers. Deep, effortless bass and a big, open sound.")
          .make("Pioneer", "SX-1980")
          .rx(15, 15000, 4)
          .amp(Amp::Clean, 1.0f, 1.0f, 0, 0.02f)
          .hum(Hum::Transformer, 0.0003f)
          .hiss(0.0006f)
          .spk(30, 0.8f, 15000, 0.6f)
          .peak(45, 6.0f, 0.8f)
          .peak(400, -2.5f, 0.8f)
          .peak(10000, 5.0f, 0.8f));
  add(B("technics-receiver", "home", "Technics Stereo Receiver", "1980s", FM, true, false, Room::Bedroom,
        "Modeled on a 1980s Technics stereo receiver. Clean and cool, with crisp, bright treble and a slightly "
        "lean midrange.")
          .make("Technics", "Stereo Receiver")
          .rx(20, 15000, 4)
          .amp(Amp::Clean, 1.0f, 1.0f)
          .hiss(0.0006f)
          .spk(60, 0.9f, 15000, 0.65f)
          .peak(100, 2.0f, 1.0f)
          .peak(800, -3.5f, 0.8f)
          .peak(3500, 3.0f, 1.0f)
          .peak(12000, 5.0f, 0.8f));
  add(B("shelf-system-1997", "home", "Shelf Stereo Mini System", "1997", FM, true, false, Room::LivingRoom,
        "A 1990s shelf stereo with bass boost switched on. Big bass and glossy treble.")
          .rx(30, 15000, 2)
          .width(0.8f)
          .agc(0.2f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0008f)
          .spk(75, 1.3f, 15000, 0.7f)
          .peak(100, 6.0f, 1.1f)
          .peak(6000, 4.0f, 1.0f)
          .peak(500, -2.0f, 0.8f)
          .box(1.2f, 0.15f, 0.1f));
  add(B("audiophile-tuner", "home", "Audiophile FM Tuner", "2000s", FM, true, false, Room::LivingRoom,
        "A high-end FM tuner on a good system. The cleanest FM sound, with hiss only when the signal is weak.")
          .rx(15, 15000, 6)
          .reception(0.6f, 1.0f)
          .amp(Amp::Clean, 1.0f, 1.0f)
          .hiss(0.0004f)
          .spk(30, 0.7f, 0, 0.7f));

  // ---------------- HD Radio, DAB and satellite ----------------
  add(B("dab-first-gen", "digital", "First-Generation DAB Radio", "1999", Band::DAB, true, false,
        Room::LivingRoom, "One of the first DAB digital radios, from around 1999. A slightly metallic, swishy treble.")
          .rx(50, 0, 2)
          .width(0.7f)
          .agc(0.15f, 10, 300)
          .codec(Codec::DABMP2, 0.5f)
          .amp(Amp::IC, 1.0f, 1.0f)
          .spk(110, 1.2f, 11000, 0.8f)
          .peak(150, 3.0f, 1.2f)
          .peak(900, 1.5f, 1.0f)
          .peak(6000, 3.0f, 1.5f)
          .box(1.5f, 0.25f, 0.15f));
  add(B("pure-evoke", "digital", "Pure Evoke DAB Radio", "2000s", Band::DAB, false, false, Room::Kitchen,
        "Modeled on a Pure Evoke, an early and popular DAB radio in a wooden case. Warm and woody, with the "
        "swirly, metallic edge of early digital radio.")
          .make("Pure", "Evoke")
          .rx(80, 0, 2)
          .agc(0.2f, 10, 300)
          .codec(Codec::DABMP2, 0.55f)
          .amp(Amp::IC, 1.05f, 0.9f)
          .spk(150, 1.2f, 11000, 0.8f)
          .peak(160, 3.5f, 1.2f)
          .peak(1000, 1.0f, 1.2f)
          .peak(3500, 2.5f, 1.5f)
          .box(1.4f, 0.35f, 0.22f));
  add(B("xm-skyfi", "digital", "Delphi SkyFi XM Receiver (via FM)", "2000s", Band::Satellite, true, false,
        Room::Car,
        "Modeled on the Delphi SkyFi, an early plug-in XM satellite receiver most people heard through the car's "
        "own FM radio. Satellite sound with FM hiss on top and a narrowed stereo picture.")
          .make("Delphi", "SkyFi")
          .rx(40, 15000, 2)
          .width(0.4f)
          .agc(0.3f, 10, 300)
          .codec(Codec::Satellite, 0.4f)
          .relay(0.006f)
          .amp(Amp::IC, 1.05f, 0.95f)
          .hiss(0.0008f)
          .spk(70, 1.0f, 11000, 0.7f)
          .peak(150, 3.0f, 1.0f)
          .peak(800, -2.0f, 1.0f)
          .peak(3500, 3.5f, 1.0f)
          .box(1.6f, 0.15f, 0.15f));
  add(B("sirius-starmate", "digital", "Sirius Starmate Satellite Receiver", "2000s", Band::Satellite, true, false,
        Room::Car,
        "Modeled on a Sirius Starmate plug-and-play satellite receiver in a 2000s car. Swishy, thin satellite "
        "sound, with short dropouts when the sky is blocked.")
          .make("Sirius", "Starmate")
          .rx(50, 0, 2)
          .width(0.7f)
          .agc(0.25f, 10, 300)
          .codec(Codec::Satellite, 0.3f)
          .amp(Amp::IC, 1.05f, 0.95f)
          .hiss(0.0008f)
          .spk(180, 1.0f, 12000, 0.7f)
          .peak(3000, 3.5f, 1.0f)
          .peak(9000, 3.0f, 1.0f)
          .box(1.6f, 0.15f, 0.15f));
  add(B("radiosophy-hd100", "digital", "Radiosophy HD100", "2006", Band::HD, false, false, Room::Kitchen,
        "Modeled on the Radiosophy HD100, one of the first HD Radio table radios. It is slow to lock onto the "
        "digital signal and switches to and from analog abruptly, often with a jump in time.")
          .make("Radiosophy", "HD100")
          .rx(80, 14000, 2)
          .agc(0.15f, 10, 300)
          .codec(Codec::HD1, 0.8f)
          .blend(120)
          .hd(6.0f, 0.08f, -0.05f)
          .amp(Amp::IC, 1.05f, 0.9f)
          .hiss(0.0007f)
          .spk(140, 1.2f, 11000, 0.8f)
          .peak(180, 3.0f, 1.2f)
          .peak(1200, 2.5f, 1.2f)
          .peak(4000, -1.5f, 1.2f)
          .box(1.2f, 0.35f, 0.22f));
  add(B("polk-i-sonic", "digital", "Polk Audio I-Sonic", "2006", Band::HD, true, false, Room::LivingRoom,
        "Modeled on the Polk Audio I-Sonic, an early HD Radio entertainment system with Polk speakers. A full, "
        "punchy stereo sound with real bass and a smooth blend between analog and digital.")
          .make("Polk Audio", "I-Sonic")
          .rx(40, 15000, 2)
          .width(0.45f)
          .agc(0.1f, 10, 300)
          .codec(Codec::HD1, 0.85f)
          .blend(60)
          .hd(4.5f, 0.4f, 0.02f)
          .amp(Amp::IC, 1.0f, 1.0f)
          .hiss(0.0005f)
          .spk(65, 1.2f, 15000, 0.7f)
          .peak(85, 5.0f, 1.1f)
          .peak(500, -1.5f, 1.0f)
          .peak(3000, 2.0f, 1.3f)
          .box(1.5f, 0.25f, 0.15f));
  add(B("boston-recepter-hd", "digital", "Boston Acoustics Recepter Radio HD", "2007", Band::HD, false, false,
        Room::Bedroom,
        "Modeled on the Boston Acoustics Recepter Radio HD, a compact table radio known for its rich sound. One "
        "speaker but a full, rounded tone, and an even, gentle blend between analog and digital.")
          .make("Boston Acoustics", "Recepter Radio HD")
          .rx(60, 14000, 2)
          .agc(0.12f, 10, 300)
          .codec(Codec::HD1, 0.85f)
          .blend(90)
          .hd(5.0f, 0.25f, 0.0f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0006f)
          .spk(90, 1.15f, 12000, 0.75f)
          .peak(130, 4.0f, 1.1f)
          .peak(900, -1.0f, 1.0f)
          .peak(3200, 2.0f, 1.4f)
          .box(1.4f, 0.3f, 0.2f));
  add(B("sony-xdr-f1hd", "digital", "Sony XDR-F1HD Tuner", "2007", Band::HD, true, false, Room::LivingRoom,
        "Modeled on Sony's XDR-F1HD, a home HD Radio tuner famous with radio hobbyists for its strong reception, "
        "heard through hi-fi speakers. It locks quickly and holds the digital signal where other radios fall "
        "back to analog.")
          .make("Sony", "XDR-F1HD")
          .rx(20, 15000, 4)
          .codec(Codec::HD1, 0.9f)
          .blend(40)
          .hd(3.5f, 0.3f, 0.15f)
          .reception(0.6f, 1.0f)
          .amp(Amp::Clean, 1.0f, 1.0f)
          .hiss(0.0004f)
          .spk(40, 0.8f, 15000, 0.65f)
          .peak(60, 3.0f, 0.9f)
          .peak(250, -1.5f, 1.0f)
          .peak(2500, 2.5f, 1.0f)
          .peak(12000, -1.5f, 1.0f));
  add(B("insignia-ns-hd01", "digital", "Insignia NS-HD01 Pocket HD Radio", "2009", Band::HD, true, true,
        Room::None,
        "Modeled on the Insignia NS-HD01, a small pocket HD Radio, heard on basic earbuds: thin and forward. Weak "
        "signals send it back to hissy analog often, and the switch can jump back and forth in time.")
          .make("Insignia", "NS-HD01")
          .rx(30, 15000, 2)
          .agc(0.15f, 10, 300)
          .reception(1.0f, 1.0f, 0.1f)
          .codec(Codec::HD1, 0.75f)
          .blend(100)
          .hd(5.5f, 0.15f, -0.1f)
          .amp(Amp::IC, 1.0f, 0.9f)
          .hiss(0.0012f)
          .spk(160, 0.9f, 12000, 0.7f)
          .peak(1400, 4.0f, 1.1f)
          .peak(4200, -2.5f, 1.5f)
          .peak(8000, 2.5f, 1.5f));
  add(B("hd-tabletop", "digital", "HD Radio Tabletop Receiver (HD1)", "2010s", Band::HD, true, false,
        Room::LivingRoom,
        "An HD Radio table receiver on a station's main HD1 channel. Clean digital sound; when the signal "
        "fades it blends back to analog FM.")
          .rx(50, 15000, 2)
          .width(0.35f)
          .agc(0.1f, 10, 300)
          .codec(Codec::HD1, 0.85f)
          .blend(0)
          .amp(Amp::IC, 1.0f, 1.0f)
          .hiss(0.0005f)
          .spk(95, 1.0f, 14000, 0.7f)
          .peak(110, 3.0f, 1.2f)
          .peak(700, -2.0f, 1.0f)
          .peak(4500, 2.5f, 1.2f)
          .box(1.4f, 0.25f, 0.15f));
  add(B("hd-subchannel", "digital", "HD Radio on an HD2/HD3 Channel", "2010s", Band::HD, true, false,
        Room::LivingRoom,
        "An HD Radio tuned to an extra HD2 or HD3 channel. Lower-bitrate digital with swirly treble; when the "
        "signal fades it drops out, because these channels have no analog backup.")
          .rx(50, 0, 2)
          .width(0.35f)
          .agc(0.1f, 10, 300)
          .codec(Codec::HDSub, 0.35f)
          .amp(Amp::IC, 1.0f, 1.0f)
          .hiss(0.0005f)
          .spk(95, 1.0f, 14000, 0.7f)
          .peak(110, 3.0f, 1.2f)
          .peak(700, -2.0f, 1.0f)
          .peak(4500, 2.5f, 1.2f)
          .box(1.4f, 0.25f, 0.15f));
  add(B("hd-portable", "digital", "HD Radio Portable", "2010s", Band::HD, true, true, Room::None,
        "A portable HD Radio with small speakers. You can hear it switch between digital and analog when the "
        "signal is weak.")
          .rx(120, 15000, 2)
          .width(0.3f)
          .agc(0.2f, 10, 300)
          .reception(1.0f, 1.0f, 0.15f)
          .codec(Codec::HD1, 0.75f)
          .blend(180)
          .amp(Amp::IC, 1.1f, 0.9f)
          .hiss(0.0008f)
          .spk(180, 1.2f, 10000, 0.8f)
          .peak(1200, 3.0f, 1.4f)
          .peak(3500, 2.0f, 2.0f)
          .box(0.9f, 0.35f, 0.22f));
  add(B("sangean-hd-portable", "digital", "Sangean HD Radio Portable", "2010s", Band::HD, false, true,
        Room::Kitchen,
        "Modeled on a 2010s Sangean HD Radio portable. A clear, compact mono speaker and a quick, clean blend "
        "between analog and digital.")
          .make("Sangean", "HD Radio Portable")
          .rx(100, 14000, 2)
          .agc(0.2f, 10, 300)
          .codec(Codec::HD1, 0.8f)
          .blend(50)
          .hd(4.0f, 0.2f, -0.04f)
          .amp(Amp::IC, 1.05f, 0.9f)
          .hiss(0.0008f)
          .spk(170, 1.25f, 10000, 0.85f)
          .peak(250, 2.5f, 1.2f)
          .peak(1500, 3.0f, 1.3f)
          .peak(5000, -2.0f, 1.3f)
          .box(0.9f, 0.38f, 0.24f));
  add(B("sangean-hdr18", "digital", "Sangean HDR-18", "2010s", Band::HD, false, false, Room::LivingRoom,
        "Modeled on the Sangean HDR-18, a wooden HD Radio table radio. A warm wooden cabinet and a slow, smooth "
        "blend that hides the change between analog and digital.")
          .make("Sangean", "HDR-18")
          .rx(60, 14000, 2)
          .agc(0.12f, 10, 300)
          .codec(Codec::HD1, 0.85f)
          .blend(30)
          .hd(4.0f, 0.6f, 0.03f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0006f)
          .spk(80, 1.05f, 11000, 0.7f)
          .peak(110, 3.5f, 1.0f)
          .peak(1000, 3.0f, 0.8f)
          .peak(4500, -3.0f, 1.0f)
          .box(1.8f, 0.3f, 0.2f));
  add(B("satellite-dock", "digital", "Satellite Radio Home Dock", "2010s", Band::Satellite, true, false,
        Room::LivingRoom, "A satellite radio receiver in a speaker dock at home. Digital and a little swishy.")
          .rx(110, 0, 2)
          .width(0.4f)
          .agc(0.2f, 10, 300)
          .codec(Codec::Satellite, 0.45f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .spk(90, 1.2f, 10000, 0.8f)
          .peak(100, 4.0f, 1.2f)
          .peak(600, -2.0f, 1.0f)
          .peak(2500, 1.5f, 1.4f)
          .box(1.0f, 0.3f, 0.2f));
  add(B("wifi-radio", "digital", "Wi-Fi Internet Radio", "2010s", Band::Direct, false, false, Room::Kitchen,
        "A tabletop internet radio playing the stream through a 3-inch speaker.")
          .agc(0.15f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.95f)
          .spk(120, 1.1f, 12000, 0.8f)
          .peak(180, 3.0f, 1.0f)
          .peak(2000, 2.0f, 1.2f)
          .box(1.1f, 0.3f, 0.2f));
  add(B("roberts-revival", "digital", "Roberts Revival DAB Radio", "2010s", Band::DAB, false, true,
        Room::LivingRoom,
        "Modeled on a Roberts Revival, the British DAB radio styled after its 1950s ancestor. Warm and "
        "soft-edged, with DAB+ sound that is cleaner than the early DAB sets.")
          .make("Roberts", "Revival")
          .rx(90, 0, 2)
          .agc(0.15f, 10, 300)
          .codec(Codec::DABPlus, 0.5f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .spk(120, 1.15f, 9000, 0.75f)
          .peak(170, 3.5f, 1.1f)
          .peak(700, 1.5f, 1.0f)
          .peak(3000, -1.5f, 1.2f)
          .box(1.3f, 0.35f, 0.22f));
  add(B("dab-plus", "digital", "DAB+ Digital Portable", "2015", Band::DAB, true, true, Room::Kitchen,
        "A DAB+ digital portable as used in Europe and Australia. Clean but slightly swishy, and it bubbles "
        "when the signal is weak.")
          .rx(80, 0, 2)
          .width(0.6f)
          .agc(0.2f, 10, 300)
          .codec(Codec::DABPlus, 0.45f)
          .amp(Amp::IC, 1.1f, 0.9f)
          .spk(160, 1.1f, 13000, 0.8f)
          .peak(1200, 3.0f, 1.2f)
          .peak(4000, 2.0f, 1.4f)
          .box(1.1f, 0.3f, 0.2f));

  // ---------------- Shortwave and world band ----------------
  add(B("zenith-trans-oceanic", "shortwave", "Zenith Trans-Oceanic", "1950s", Band::Shortwave, false, true,
        Room::Outdoors,
        "Modeled on a 1950s Zenith Trans-Oceanic, the famous tube portable for listening around the world. Warm "
        "tube sound from a good-sized speaker, with the deep fades, flutter and fading distortion of shortwave.")
          .make("Zenith", "Trans-Oceanic")
          .rx(150, 3800, 6)
          .agc(0.5f, 20, 500)
          .amp(Amp::Tube, 1.2f, 0.9f, 0, 0.15f)
          .hiss(0.002f)
          .spk(160, 1.1f, 4200, 0.85f)
          .peak(350, 3.0f, 1.2f)
          .peak(1400, 2.5f, 1.4f)
          .box(1.6f, 0.35f, 0.22f));
  add(B("hallicrafters-s38", "shortwave", "Hallicrafters S-38", "1950s", Band::Shortwave, false, false,
        Room::Garage,
        "Modeled on the Hallicrafters S-38, a low-cost shortwave receiver many listeners started on. Broad and "
        "noisy, with hum from its simple power supply and a small built-in speaker.")
          .make("Hallicrafters", "S-38")
          .rx(200, 4500, 4)
          .agc(0.3f, 20, 400)
          .reception(1.3f, 1.1f)
          .amp(Amp::Tube, 1.4f, 0.8f, 0, 0.2f)
          .hum(Hum::ACDC, 0.006f)
          .hiss(0.0025f)
          .spk(260, 1.4f, 4000, 1.1f)
          .peak(900, 4.0f, 1.5f)
          .peak(2200, 3.0f, 1.8f)
          .box(0.8f, 0.45f, 0.3f));
  add(B("comm-receiver-1955", "shortwave", "Tube Communications Receiver", "1955", Band::Shortwave, false, false,
        Room::None, "A big tube communications receiver with a narrow filter. Deep fading, hum and a very narrow sound.")
          .rx(250, 2400, 8)
          .agc(0.6f, 30, 800)
          .reception(1.0f, 1.3f)
          .amp(Amp::Tube, 1.1f, 1.0f, 0, 0.1f)
          .hum(Hum::TubeFullWave, 0.003f)
          .hiss(0.002f)
          .spk(100, 1.0f, 3500, 0.8f)
          .peak(300, 2.5f, 1.2f)
          .peak(1500, 2.0f, 1.4f)
          .box(2.4f, 0.35f, 0.2f));
  add(B("realistic-dx160", "shortwave", "Realistic DX-160", "1975", Band::Shortwave, false, false, Room::Bedroom,
        "Modeled on the Realistic DX-160, Radio Shack's solid-state shortwave receiver for hobbyists. Brighter "
        "and harder-edged than the tube receivers before it, with a little transformer hum.")
          .make("Radio Shack (Realistic)", "DX-160")
          .rx(220, 3800, 6)
          .agc(0.55f, 10, 400)
          .amp(Amp::Transistor, 1.15f, 0.9f, 0.012f)
          .hum(Hum::Transformer, 0.0012f)
          .hiss(0.0018f)
          .spk(230, 1.2f, 4500, 0.9f)
          .peak(1200, 3.0f, 1.4f)
          .peak(2800, 3.5f, 1.8f)
          .box(1.1f, 0.4f, 0.25f));
  add(B("panasonic-rf2200", "shortwave", "Panasonic RF-2200", "1976", Band::Shortwave, false, true,
        Room::LivingRoom,
        "Modeled on the Panasonic RF-2200, a big multiband portable loved for its sound as much as its reception. "
        "A large speaker gives shortwave a full, forward voice.")
          .make("Panasonic", "RF-2200")
          .rx(120, 4500, 6)
          .agc(0.55f, 10, 400)
          .amp(Amp::Transistor, 1.1f, 0.95f, 0.01f)
          .hiss(0.0015f)
          .spk(130, 1.05f, 5000, 0.8f)
          .peak(250, 2.5f, 1.1f)
          .peak(1100, 3.0f, 1.2f)
          .peak(3200, 1.0f, 1.5f)
          .box(1.8f, 0.33f, 0.2f));
  add(B("longwave", "shortwave", "Longwave Receiver", "1980s", Band::Longwave, false, false, Room::LivingRoom,
        "A longwave receiver as used in Europe. Very narrow and steady, with slow fades.")
          .rx(120, 3000, 6)
          .agc(0.4f, 30, 600)
          .amp(Amp::Transistor, 1.0f, 1.0f, 0.005f)
          .hiss(0.001f)
          .spk(120, 1.0f, 4000, 0.8f)
          .peak(300, 2.0f, 1.2f)
          .peak(1400, 2.0f, 1.4f)
          .box(1.8f, 0.3f, 0.2f));
  add(B("world-band-1985", "shortwave", "World Band Portable", "1985", Band::Shortwave, false, true, Room::None,
        "A world band portable on shortwave. Narrow and crackly, with fading, whistles and static crashes.")
          .rx(200, 4000, 6)
          .agc(0.6f, 10, 300)
          .amp(Amp::Transistor, 1.2f, 0.9f, 0.01f)
          .hiss(0.002f)
          .spk(250, 1.2f, 4500, 0.9f)
          .peak(1000, 3.0f, 1.4f)
          .peak(2200, 2.0f, 2.0f)
          .box(1.0f, 0.35f, 0.22f));
  add(B("sony-icf2010", "shortwave", "Sony ICF-2010", "1985", Band::Shortwave, false, true, Room::None,
        "Modeled on the Sony ICF-2010, the classic 1980s world band radio. Its synchronous detector keeps fading "
        "stations steady and clean, without the harsh distortion of ordinary receivers.")
          .make("Sony", "ICF-2010")
          .rx(120, 4800, 8)
          .agc(0.6f, 10, 300)
          .sync()
          .amp(Amp::Transistor, 1.05f, 0.95f, 0.008f)
          .hiss(0.0015f)
          .spk(170, 1.1f, 5200, 0.85f)
          .peak(350, 2.5f, 1.2f)
          .peak(2500, 3.0f, 1.5f)
          .box(1.1f, 0.35f, 0.22f));
  add(B("grundig-satellit-700", "shortwave", "Grundig Satellit 700", "1990s", Band::Shortwave, false, true,
        Room::LivingRoom,
        "Modeled on the Grundig Satellit 700, a big 1990s world band portable with a synchronous detector. "
        "Steady, clean fades and a rich, deep sound from its large speaker.")
          .make("Grundig", "Satellit 700")
          .rx(100, 5000, 8)
          .agc(0.55f, 10, 400)
          .sync()
          .amp(Amp::Transistor, 1.0f, 1.0f, 0.006f)
          .hiss(0.0012f)
          .spk(85, 1.0f, 5500, 0.75f)
          .peak(140, 4.0f, 1.0f)
          .peak(900, -1.5f, 1.0f)
          .peak(2800, 3.0f, 1.3f)
          .box(2.0f, 0.3f, 0.18f));
  add(B("sangean-ats909x", "shortwave", "Sangean ATS-909X", "2010s", Band::Shortwave, false, true, Room::Kitchen,
        "Modeled on the Sangean ATS-909X, a full-featured world band portable of the 2010s. Bright, crisp and "
        "detailed, but with no synchronous detector, so deep fades still distort.")
          .make("Sangean", "ATS-909X")
          .rx(150, 5000, 8)
          .agc(0.6f, 10, 300)
          .amp(Amp::IC, 1.05f, 0.95f)
          .hiss(0.0012f)
          .spk(180, 1.2f, 6000, 0.9f)
          .peak(400, 1.5f, 1.2f)
          .peak(2000, 2.5f, 1.4f)
          .peak(4000, 3.0f, 1.6f)
          .box(1.0f, 0.35f, 0.22f));
  add(B("tecsun-pl880", "shortwave", "Tecsun PL-880", "2014", Band::Shortwave, false, true, Room::None,
        "Modeled on the Tecsun PL-880, a DSP world band portable with a surprisingly good speaker. Clean and full "
        "for its size, and its digital filters quietly mute the noise on weak signals.")
          .make("Tecsun", "PL-880")
          .rx(120, 5000, 8)
          .agc(0.65f, 5, 200)
          .reception(0.75f, 1.0f)
          .softMute()
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.001f)
          .spk(160, 1.15f, 6000, 0.85f)
          .peak(200, 2.0f, 1.0f)
          .peak(800, -2.0f, 1.2f)
          .peak(4200, 3.5f, 1.4f)
          .box(1.0f, 0.35f, 0.22f));
  add(B("dsp-pocket-shortwave", "shortwave", "Pocket Shortwave Receiver (DSP)", "2015", Band::Shortwave, false, true,
        Room::None, "A pocket shortwave radio with a digital tuning chip. Cleaner than older sets; it softly mutes "
                    "when the signal fades.")
          .rx(250, 4500, 8)
          .agc(0.7f, 5, 150)
          .reception(0.7f, 1.0f)
          .softMute()
          .amp(Amp::IC, 1.0f, 0.9f)
          .hiss(0.001f)
          .spk(350, 1.4f, 5000, 1.0f)
          .peak(1200, 4.0f, 1.6f)
          .peak(3000, 2.0f, 2.0f)
          .box(0.6f, 0.4f, 0.25f));

  // ---------------- Transceivers, CB and scanners ----------------
  add(B("collins-kwm2", "transceiver", "Collins KWM-2", "1960s", Band::SSB, false, false, Room::LivingRoom,
        "Modeled on the Collins KWM-2, the classic 1960s single-sideband ham transceiver. Its mechanical filter "
        "gives voices a narrow, clean and very steady sound, warmed by tube audio.")
          .make("Collins", "KWM-2")
          .rx(380, 2500, 8)
          .agc(0.7f, 5, 600)
          .hang(250)
          .reception(0.9f, 0.8f)
          .tx(0.3f)
          .amp(Amp::Tube, 1.05f, 1.0f, 0, 0.08f)
          .hum(Hum::TubeFullWave, 0.0015f)
          .hiss(0.0015f)
          .spk(180, 1.0f, 3300, 0.8f)
          .peak(500, 2.0f, 1.2f)
          .peak(1500, 2.0f, 1.4f)
          .box(1.6f, 0.35f, 0.2f));
  add(B("heathkit-hw101", "transceiver", "Heathkit HW-101", "1970s", Band::SSB, false, false, Room::Garage,
        "Modeled on the Heathkit HW-101, a single-sideband ham transceiver many hams built from a kit. Narrow and "
        "a little rough, with tube hum and a small speaker.")
          .make("Heathkit", "HW-101")
          .rx(350, 2700, 6)
          .agc(0.65f, 5, 400)
          .hang(150)
          .tx(0.35f)
          .amp(Amp::Tube, 1.2f, 0.9f, 0, 0.15f)
          .hum(Hum::TubeFullWave, 0.003f)
          .hiss(0.002f)
          .spk(250, 1.3f, 3200, 1.0f)
          .peak(800, 3.0f, 1.4f)
          .peak(2000, 3.0f, 1.6f)
          .box(0.9f, 0.4f, 0.28f));
  add(B("cobra-29", "transceiver", "Cobra 29 CB Radio", "1970s", Band::CB, false, false, Room::Car,
        "Modeled on a 1970s Cobra 29, the classic trucker's CB radio. Pinched, hard-driven AM voices through a "
        "busy noise limiter, with squelch bursts and ignition noise from the road.")
          .make("Cobra", "29")
          .rx(300, 2800, 6)
          .agc(0.6f, 5, 300)
          .tx(0.55f)
          .ignition()
          .amp(Amp::Transistor, 1.3f, 0.8f, 0.02f)
          .hiss(0.002f)
          .spk(350, 1.5f, 3300, 1.2f)
          .peak(1200, 5.0f, 1.6f)
          .peak(2400, 3.0f, 1.8f)
          .box(0.7f, 0.4f, 0.3f));
  add(B("uniden-bearcat", "scanner", "Uniden Bearcat Scanner", "1990s", Band::Scanner, false, false,
        Room::Kitchen,
        "Modeled on a 1990s Uniden Bearcat desktop scanner. Fuller and less piercing than a handheld, with "
        "squelch bursts between transmissions.")
          .make("Uniden", "Bearcat Scanner")
          .rx(250, 3000, 6)
          .agc(0.6f, 5, 200)
          .reception(1.1f, 1.0f)
          .amp(Amp::IC, 1.2f, 0.85f)
          .hiss(0.0025f)
          .spk(320, 1.3f, 3500, 1.0f)
          .peak(700, 3.0f, 1.4f)
          .peak(1600, 4.0f, 1.6f)
          .box(0.8f, 0.45f, 0.28f));
  add(B("scanner", "scanner", "Police and Fire Scanner", "1990s", Band::Scanner, false, true, Room::None,
        "A handheld police and fire scanner. Narrow, harsh and clipped, with squelch tails.")
          .rx(300, 2800, 6)
          .agc(0.6f, 5, 200)
          .reception(1.2f, 1.0f)
          .amp(Amp::IC, 1.4f, 0.7f)
          .hiss(0.003f)
          .spk(450, 1.6f, 3200, 1.3f)
          .peak(1800, 7.0f, 2.2f)
          .peak(900, 2.0f, 1.4f)
          .box(0.5f, 0.45f, 0.3f));
  add(B("ham-transceiver", "transceiver", "Amateur Radio Transceiver (AM)", "2000s", AM, false, false, Room::None,
        "An amateur radio transceiver in AM mode, through its external speaker. Narrow and tightly controlled.")
          .rx(200, 3000, 8)
          .agc(0.8f, 5, 200)
          .amp(Amp::IC, 1.0f, 1.0f)
          .hiss(0.0015f)
          .spk(180, 1.1f, 3500, 0.9f)
          .peak(1000, 2.5f, 1.2f)
          .peak(2200, 3.0f, 1.6f)
          .box(1.3f, 0.3f, 0.2f));
  add(B("motorola-talkabout", "transceiver", "Motorola Talkabout Two-Way Radio", "2000s", Band::TwoWayFM, false,
        true, Room::Outdoors,
        "Modeled on a Motorola Talkabout family walkie-talkie. Narrow, compressed voices from a tiny speaker that "
        "flutter as you walk around, with squelch bursts between calls.")
          .make("Motorola", "Talkabout")
          .rx(300, 2600, 6)
          .agc(0.6f, 5, 200)
          .tx(0.45f)
          .multipath()
          .amp(Amp::IC, 1.3f, 0.75f)
          .hiss(0.002f)
          .spk(650, 1.4f, 3000, 1.3f)
          .peak(1100, 4.0f, 1.4f)
          .peak(2400, 6.0f, 1.5f)
          .box(0.45f, 0.45f, 0.3f)
          .excursion(0.45f));
  add(B("kenwood-ts590", "transceiver", "Kenwood TS-590", "2010s", Band::SSB, false, false, Room::None,
        "Modeled on the Kenwood TS-590, a 2010s shortwave ham transceiver. Clean single-sideband voices, with "
        "gentle DSP noise reduction taking the edge off the hiss.")
          .make("Kenwood", "TS-590")
          .rx(350, 2600, 8)
          .agc(0.7f, 3, 400)
          .hang(120)
          .nr(0.35f)
          .tx(0.3f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0012f)
          .spk(250, 1.25f, 3200, 1.0f)
          .peak(600, 3.0f, 1.3f)
          .peak(1500, -1.5f, 1.2f)
          .peak(2300, 3.0f, 1.5f)
          .box(1.2f, 0.35f, 0.22f));
  add(B("baofeng-uv5r", "transceiver", "Baofeng UV-5R", "2010s", Band::TwoWayFM, false, true, Room::None,
        "Modeled on the Baofeng UV-5R, a cheap handheld ham radio. Harsh and tinny, with clipped, overdriven "
        "voices and a hissy squelch.")
          .make("Baofeng", "UV-5R")
          .rx(400, 3000, 6)
          .agc(0.6f, 3, 150)
          .tx(0.7f)
          .amp(Amp::IC, 1.5f, 0.65f)
          .hiss(0.003f)
          .spk(600, 1.6f, 3400, 1.3f)
          .peak(1500, 6.0f, 1.8f)
          .peak(2700, 4.0f, 2.0f)
          .box(0.4f, 0.45f, 0.3f)
          .excursion(0.6f));
  add(B("yaesu-ft991a", "transceiver", "Yaesu FT-991A", "2010s", Band::TwoWayFM, false, false, Room::LivingRoom,
        "Modeled on the Yaesu FT-991A all-band ham transceiver, here listening to a local FM repeater. Clear, full "
        "voices for two-way radio, with a squelch burst as each call ends.")
          .make("Yaesu", "FT-991A")
          .rx(300, 3000, 6)
          .agc(0.5f, 5, 300)
          .tx(0.35f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0012f)
          .spk(300, 1.3f, 3400, 1.0f)
          .peak(900, 3.5f, 1.2f)
          .peak(2200, 4.0f, 1.4f)
          .box(1.2f, 0.35f, 0.22f));
  add(B("icom-ic7300", "transceiver", "Icom IC-7300", "2016", Band::SSB, false, false, Room::None,
        "Modeled on the Icom IC-7300, the popular software-defined ham transceiver. Strong DSP noise reduction "
        "strips away the hiss, leaving voices clean but slightly watery.")
          .make("Icom", "IC-7300")
          .rx(300, 2900, 8)
          .agc(0.7f, 3, 300)
          .hang(100)
          .nr(0.75f)
          .tx(0.3f)
          .amp(Amp::IC, 1.0f, 0.95f)
          .hiss(0.0008f)
          .spk(160, 1.1f, 4000, 0.85f)
          .peak(400, 1.5f, 1.2f)
          .peak(1500, 2.0f, 1.4f)
          .peak(2600, 2.5f, 1.6f)
          .box(1.0f, 0.35f, 0.22f));

  // ---------------- Speakers, phones and earbuds ----------------
  add(B("pillow-speaker", "modern", "Pillow Speaker", "2010s", Band::Direct, false, false, Room::None,
        "A speaker under your pillow. Muffled and close.")
          .agc(0.2f, 10, 300)
          .amp(Amp::IC, 1.0f, 0.9f)
          .spk(100, 0.9f, 3000, 0.6f)
          .peak(250, 3.0f, 1.0f)
          .peak(1500, -2.0f, 1.0f)
          .box(0.9f, 0.2f, 0.15f));
  add(B("wired-earbuds", "modern", "Wired Earbuds", "2010s", Band::Direct, true, false, Room::None,
        "A pair of wired earbuds. Clear stereo with light bass.")
          .amp(Amp::Clean, 1.0f, 1.0f)
          .spk(40, 0.7f, 16000, 0.7f)
          .peak(80, -3.0f, 0.8f)
          .peak(3000, 3.0f, 1.5f)
          .peak(7000, 2.0f, 2.0f));
  add(B("jbl-flip", "modern", "JBL Flip Bluetooth Speaker", "2010s", Band::Direct, true, true, Room::Outdoors,
        "Modeled on a JBL Flip, the cylinder-shaped Bluetooth speaker. Punchy, boosted bass and a bright, "
        "energetic top, with the occasional Bluetooth hiccup.")
          .make("JBL", "Flip")
          .width(0.25f)
          .agc(0.6f, 3, 150)
          .codec(Codec::Bluetooth, 0.75f)
          .amp(Amp::IC, 1.2f, 0.85f)
          .spk(85, 1.5f, 15000, 0.75f, 4)
          .peak(100, 6.0f, 1.2f)
          .peak(600, -2.0f, 1.0f)
          .peak(5000, 3.0f, 1.3f)
          .box(0.7f, 0.3f, 0.18f)
          .excursion(0.35f));
  add(B("amazon-echo-dot", "modern", "Amazon Echo Dot", "2010s", Band::Direct, false, false, Room::Kitchen,
        "Modeled on an Amazon Echo Dot, the hockey-puck smart speaker. A small speaker that is fine for voices "
        "but thin on music, with little real bass.")
          .make("Amazon", "Echo Dot")
          .agc(0.8f, 2, 120)
          .amp(Amp::IC, 1.2f, 0.85f)
          .spk(200, 1.4f, 12000, 0.8f)
          .peak(260, 4.0f, 1.2f)
          .peak(1000, -1.0f, 1.0f)
          .peak(3500, 2.5f, 1.4f)
          .box(0.5f, 0.3f, 0.2f)
          .excursion(0.45f));
  add(B("apple-earpods", "modern", "Apple EarPods", "2012", Band::Direct, true, false, Room::None,
        "Modeled on Apple's wired EarPods. Bright and forward with light bass, since they sit loosely in the ear "
        "rather than sealing it.")
          .make("Apple", "EarPods")
          .amp(Amp::Clean, 1.0f, 1.0f)
          .spk(130, 0.7f, 15000, 0.7f)
          .peak(2000, 5.0f, 1.2f)
          .peak(4500, -2.0f, 1.5f)
          .peak(9000, 3.0f, 1.5f));
  add(B("bose-soundlink-mini", "modern", "Bose SoundLink Mini", "2013", Band::Direct, false, true, Room::Kitchen,
        "Modeled on the Bose SoundLink Mini Bluetooth speaker. Remarkably deep, round bass for such a small box, "
        "with a smooth, slightly soft top.")
          .make("Bose", "SoundLink Mini")
          .agc(0.5f, 3, 200)
          .codec(Codec::Bluetooth, 0.75f)
          .amp(Amp::IC, 1.15f, 0.85f)
          .spk(60, 1.6f, 9000, 0.7f, 4)
          .peak(80, 7.0f, 1.0f)
          .peak(500, -3.0f, 1.0f)
          .peak(1500, 2.0f, 1.0f)
          .peak(5000, -3.0f, 1.0f)
          .box(0.8f, 0.3f, 0.18f)
          .excursion(0.35f));
  add(B("bluetooth-mini", "modern", "Bluetooth Mini Speaker", "2016", Band::Direct, false, true, Room::Outdoors,
        "A palm-sized Bluetooth speaker. A bass bump from its passive radiator and a little codec swish.")
          .agc(0.7f, 3, 150)
          .codec(Codec::Bluetooth, 0.7f)
          .amp(Amp::IC, 1.2f, 0.85f)
          .spk(110, 1.6f, 13000, 0.8f, 4)
          .peak(120, 6.0f, 1.4f)
          .peak(2500, 3.0f, 1.5f)
          .box(0.6f, 0.3f, 0.2f)
          .excursion(0.4f));
  add(B("sonos-one", "modern", "Sonos One", "2017", Band::Direct, false, false, Room::LivingRoom,
        "Modeled on a Sonos One smart speaker. Balanced and full, with tight bass and clear, even treble: the "
        "most hi-fi of the smart speakers here.")
          .make("Sonos", "One")
          .agc(0.4f, 5, 250)
          .amp(Amp::IC, 1.0f, 0.95f)
          .spk(60, 1.0f, 16000, 0.7f)
          .peak(80, 3.0f, 1.0f)
          .peak(400, -1.0f, 1.0f)
          .peak(3000, 1.5f, 1.2f)
          .peak(10000, 1.5f, 1.0f)
          .box(1.2f, 0.2f, 0.12f));
  add(B("smart-speaker", "modern", "Smart Speaker", "2018", Band::Direct, false, false, Room::Kitchen,
        "A cylinder-shaped smart speaker that fills the room. Boosted bass and a limiter that keeps it loud.")
          .agc(0.6f, 5, 200)
          .amp(Amp::IC, 1.0f, 0.9f)
          .spk(80, 1.2f, 12000, 0.7f)
          .peak(100, 5.0f, 1.4f)
          .peak(2500, 2.5f, 1.2f)
          .peak(8000, -1.5f, 1.0f)
          .box(1.2f, 0.2f, 0.12f));
  add(B("smart-speaker-mini", "modern", "Mini Smart Speaker", "2019", Band::Direct, false, false, Room::Bedroom,
        "A small puck-shaped smart speaker. Light bass and audible pumping from its limiter.")
          .agc(0.8f, 2, 120)
          .amp(Amp::IC, 1.2f, 0.85f)
          .spk(150, 1.4f, 14000, 0.8f)
          .peak(180, 5.0f, 1.2f)
          .peak(3000, 3.0f, 1.5f)
          .box(0.6f, 0.3f, 0.2f)
          .excursion(0.4f));
  add(B("google-nest-mini", "modern", "Google Nest Mini", "2019", Band::Direct, false, false, Room::Bedroom,
        "Modeled on a Google Nest Mini. A tiny fabric-covered speaker with a boosted upper bass that makes music "
        "sound bigger than it is, but boomy and closed-in.")
          .make("Google", "Nest Mini")
          .agc(0.8f, 2, 120)
          .amp(Amp::IC, 1.2f, 0.85f)
          .spk(190, 1.8f, 10000, 0.8f)
          .peak(230, 6.0f, 1.4f)
          .peak(700, -3.0f, 1.2f)
          .peak(2200, 3.0f, 1.4f)
          .peak(6000, -3.0f, 1.2f)
          .box(0.5f, 0.3f, 0.2f)
          .excursion(0.45f));
  add(B("phone-speaker", "modern", "Phone Speaker", "2020", Band::Direct, false, true, Room::None,
        "The built-in speaker of a phone held at arm's length. Tiny, harsh and squashed.")
          .agc(0.8f, 2, 100)
          .amp(Amp::IC, 1.3f, 0.8f)
          .spk(650, 1.4f, 9000, 1.0f)
          .peak(1500, 4.0f, 1.2f)
          .peak(3500, 5.0f, 1.8f)
          .peak(6000, 2.0f, 2.0f)
          .box(0.3f, 0.35f, 0.25f)
          .excursion(0.6f));
  add(B("laptop-speakers", "modern", "Laptop Speakers", "2020", Band::Direct, true, true, Room::None,
        "The small speakers built into a laptop. Thin stereo with a plastic resonance.")
          .width(0.5f)
          .agc(0.4f, 2, 150)
          .amp(Amp::IC, 1.1f, 0.9f)
          .spk(250, 1.3f, 15000, 0.7f)
          .peak(350, 4.0f, 1.3f)
          .peak(900, 3.0f, 2.5f)
          .peak(4500, 2.0f, 1.4f)
          .box(0.5f, 0.4f, 0.25f)
          .excursion(0.4f));
  add(B("apple-homepod-mini", "modern", "Apple HomePod mini", "2020", Band::Direct, false, false,
        Room::LivingRoom,
        "Modeled on Apple's HomePod mini. A small sphere with surprisingly deep, controlled bass and a smooth, "
        "room-filling sound for its size.")
          .make("Apple", "HomePod mini")
          .agc(0.5f, 3, 200)
          .amp(Amp::IC, 1.0f, 0.9f)
          .spk(95, 1.3f, 15000, 0.75f, 4)
          .peak(120, 5.0f, 1.2f)
          .peak(1500, -1.5f, 1.0f)
          .peak(5000, 1.5f, 1.2f)
          .box(0.8f, 0.25f, 0.15f)
          .excursion(0.3f));
  add(B("iphone-speaker", "modern", "iPhone Speakers", "2020s", Band::Direct, true, true, Room::None,
        "Modeled on a recent iPhone playing through its own two speakers. Clear and loud for a phone, with a "
        "little stereo spread but almost no bass.")
          .make("Apple", "iPhone Speakers")
          .width(0.3f)
          .agc(0.7f, 2, 120)
          .amp(Amp::IC, 1.2f, 0.85f)
          .spk(450, 1.6f, 14000, 0.8f)
          .peak(600, 3.0f, 1.4f)
          .peak(2500, 2.0f, 1.3f)
          .peak(6000, 3.0f, 1.5f)
          .box(0.3f, 0.35f, 0.25f)
          .excursion(0.55f));
  // Researched models, voiced from their data rows.
  size_t rows = 0;
  const dsp::ModelRow* row = dsp::modelRows(rows);
  v.reserve(v.size() + rows);
  for (size_t i = 0; i < rows; ++i) v.push_back(dsp::voiceModel(row[i]));
  return v;
}

std::vector<ProfileCategory> buildCategories() {
  return {
      {"original", "Original Sound", "The stream exactly as the station sends it."},
      {"vintage", "Crystal and Tube Radios", "Crystal sets and tube radios from the 1920s to the 1950s."},
      {"transistor", "Pocket and Transistor Radios", "Pocket and transistor radios, from the first one in 1954 to today."},
      {"clock", "Clock Radios", "Bedside radios, from motor-driven clocks and flip numbers to sunrise lamps."},
      {"portable", "Portable and Tabletop Radios", "Portables and table radios for the kitchen, workshop, shower and living room."},
      {"boombox", "Boomboxes", "Big stereo boomboxes of the 1980s."},
      {"weather", "Weather Radios", "NOAA weather receivers and hand-crank emergency radios."},
      {"car", "Car Radios", "Car radios, from 1950s tube sets to today's HD Radio dashboards."},
      {"home", "Home Stereos and Tuners", "Console stereos, receivers, shelf systems and hi-fi tuners."},
      {"digital", "HD Radio, DAB and Satellite", "HD Radio, DAB, satellite and internet radios."},
      {"shortwave", "Shortwave and World Band", "World band portables, communications receivers and longwave."},
      {"transceiver", "Transceivers and CB Radios", "Ham transceivers, CB radios and walkie-talkies."},
      {"scanner", "Police Scanners",
       "Police, fire and weather scanners, from crystal-controlled sets to today's digital trunking scanners."},
      {"modern", "Speakers, Phones and Earbuds", "Smart speakers, Bluetooth speakers, phones, laptops and earbuds."},
  };
}

}  // namespace

namespace dsp {

const std::vector<ProfileDef>& profileDefs() {
  static std::vector<ProfileDef> defs = [] {  // not const: see setProfileDefForTest
    std::vector<ProfileDef> v = buildCatalog();
    const std::vector<ProfileCategory> cats = buildCategories();
    std::unordered_map<std::string, int> catOrder;
    for (size_t i = 0; i < cats.size(); ++i) catOrder[cats[i].id] = int(i);
    std::vector<std::pair<int, size_t>> keys;  // category -> position
    for (size_t i = 0; i < v.size(); ++i) {
      auto it = catOrder.find(v[i].info.categoryId);
      keys.push_back({it == catOrder.end() ? int(cats.size()) : it->second, i});
    }
    std::stable_sort(keys.begin(), keys.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<ProfileDef> sorted;
    sorted.reserve(v.size());
    for (const auto& k : keys) sorted.push_back(std::move(v[k.second]));
    return sorted;
  }();
  return defs;
}

void setProfileDefForTest(size_t idx, const ProfileDef& d) {
  const_cast<std::vector<ProfileDef>&>(profileDefs()).at(idx) = d;
}

int profileIndex(const std::string& id) {
  static const std::unordered_map<std::string, int> index = [] {
    std::unordered_map<std::string, int> m;
    const auto& d = profileDefs();
    for (size_t i = 0; i < d.size(); ++i) m.emplace(d[i].info.id, int(i));  // first wins on a duplicate
    return m;
  }();
  auto it = index.find(id);
  return it == index.end() ? -1 : it->second;
}

}  // namespace dsp

const std::vector<ProfileCategory>& profileCategories() {
  static const std::vector<ProfileCategory> cats = buildCategories();
  return cats;
}

const std::vector<RadioProfileInfo>& radioProfiles() {
  static const std::vector<RadioProfileInfo> infos = [] {
    std::vector<RadioProfileInfo> v;
    for (const auto& d : dsp::profileDefs()) v.push_back(d.info);
    return v;
  }();
  return infos;
}

const RadioProfileInfo* findProfile(const std::string& id) {
  const int i = dsp::profileIndex(id);
  return i < 0 ? nullptr : &radioProfiles()[size_t(i)];
}

const char* bandName(Band b) {
  switch (b) {
    case Band::Direct: return "Internet stream";
    case Band::AM: return "AM";
    case Band::FM: return "FM stereo";
    case Band::FMMono: return "FM mono";
    case Band::HD: return "HD Radio";
    case Band::DAB: return "DAB digital";
    case Band::Weather: return "NOAA weather band";
    case Band::Shortwave: return "Shortwave";
    case Band::Longwave: return "Longwave";
    case Band::Satellite: return "Satellite";
    case Band::Scanner: return "Scanner";
    case Band::SSB: return "Single sideband (SSB)";
    case Band::CB: return "CB radio (AM)";
    case Band::TwoWayFM: return "Two-way radio (narrow FM)";
  }
  return "";
}

const char* roomName(Room r) {
  switch (r) {
    case Room::None: return "No room";
    case Room::Bedroom: return "Bedroom";
    case Room::Kitchen: return "Kitchen";
    case Room::LivingRoom: return "Living room";
    case Room::Car: return "Car";
    case Room::Garage: return "Garage";
    case Room::Bathroom: return "Bathroom";
    case Room::Outdoors: return "Outdoors";
    case Room::Hall: return "Large hall";
    case Room::Count: break;
  }
  return "";
}

}  // namespace wd
