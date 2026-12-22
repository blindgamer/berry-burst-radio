// Functions each platform implements (mac/platform_mac.mm, win/platform_win.cpp).
#pragma once
#include <atomic>
#include <memory>
#include <string>
#include "audio_out.h"
#include "decoder.h"
#include "encoder.h"
#include "http.h"

namespace wd {

std::string platformName();          // "Mac" or "Windows"
std::string platformAppDataDir();    // created if missing; Mac: ~/Library/Application Support/Berry Burst Radio,
                                     // Windows: %APPDATA%\Berry Burst Radio
std::string platformCountryCode();   // from the system region ("US"), "" if unknown
void platformInitNetworking();       // WSAStartup on Windows; nothing on Mac
// TLS transport for https:// (one hop, never follows redirects itself)
std::unique_ptr<HttpConnection> platformOpenHttps(const HttpRequest& req, std::string& err,
                                                  const std::atomic<bool>* cancel);
std::unique_ptr<Decoder> platformCreateDecoder();
std::unique_ptr<AudioOutput> platformCreateAudioOutput();
std::unique_ptr<AacEncoder> platformCreateAacEncoder();  // for recordings saved as .m4a
std::string platformMusicFolder();   // Mac: ~/Music; Windows: the user's Music folder
bool platformOpenFolder(const std::string& path);  // shows the folder in Finder or File Explorer

}  // namespace wd
