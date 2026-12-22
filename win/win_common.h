// Berry Burst Radio for Windows — shared Windows helpers (UTF-8 <-> UTF-16, COM pointers, errors).
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace wdw {

using Microsoft::WRL::ComPtr;

std::wstring u16(const std::string& s);
std::string u8(const std::wstring& s);
std::string u8(const wchar_t* s, int len = -1);
std::string hrText(HRESULT hr);          // "0x80070005 (Access is denied.)"
std::string winErrText(DWORD err);       // "5 (Access is denied.)"
std::wstring exeDir();                    // folder of the exe, no trailing backslash

// GetProcAddress without -Wcast-function-type noise.
template <typename F>
F procAddress(HMODULE mod, const char* name) {
  if (!mod) return nullptr;
  FARPROC p = GetProcAddress(mod, name);
  return reinterpret_cast<F>(reinterpret_cast<void*>(p));
}

}  // namespace wdw
