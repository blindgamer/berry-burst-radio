// Headless check of the whole chain, used by the Mac CLI (wdcli selftest) and by
// "Berry Burst Radio.exe --selftest" on Windows (testers send back the report).
#pragma once
#include <functional>
#include <string>

namespace wd {

// Runs: directory lookup (https), a plain-http stream, a playlist station, an AAC station, an HLS
// station, decoding each for a few seconds, every radio profile through the sound engine, and (when
// withAudioDevice) opening the audio device and playing a short quiet tone. progress() gets one line
// per step as it happens. Returns the whole report; ok is false if any required step failed.
std::string runSelfTest(const std::function<void(const std::string&)>& progress, bool& ok,
                        bool withAudioDevice = true);

// The recording part alone: writes WAV, FLAC and AAC (.m4a) test files into dir (kept when keepFiles, so other
// tools can check them) and checks stream addresses typed by hand.
std::string runRecordingTest(const std::string& dir, bool keepFiles, bool& ok);

// The internet-only list and its scanner, offline (canned answers; the app's own list is left as it was).
std::string runInternetListTest(bool& ok);

}  // namespace wd
