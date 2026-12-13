#pragma once
#include <windows.h>
#include <string>

namespace Preferences {
enum class Startup { off, on, unavailable };
Startup startup();
bool toggleStartup();

bool managesAudio();
bool toggleAudio();
bool showAudio();
bool hideAudio();
std::wstring playbackId(const std::wstring &name);
bool routeAudio(DWORD pid, const std::wstring &id, const std::wstring &name, HANDLE stop);
}
