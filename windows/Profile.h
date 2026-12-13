#pragma once
#include <windows.h>
#include <string>

namespace Profile {
struct Settings {
    std::wstring address, directory, display, audio, firewall;
    int port = 0;
};

// Only fixed diagnostics are reported to the tray/log. Never echo a bad
// settings value, enrollment code, Sunshine output or peer response.
struct Error { const char *message; };
inline void require(bool ok, const char *message) {
    if (!ok) throw Error{message};
}
std::wstring path(const wchar_t *name);
std::string readFile(const std::wstring &file, DWORD limit);
Settings load();
std::wstring displayId(const Settings &settings);
std::wstring discover();
std::string verifyCapture(const std::string &output, const std::wstring &display,
                          const std::wstring &audio);
}
