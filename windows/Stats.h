#pragma once
#include <windows.h>
#include <string>

namespace Stats {
extern HWND window;
bool show(HWND owner);
void stateChanged(const wchar_t *label, bool streaming);
struct Sample {
    int fps = -1, encodeUs = -1, rttUs = -1, cpuTenths = -1, ramMiB = -1, uploadKbps = -1;
    bool audio = false;
};
void publish(const Sample &sample);
void refresh();
std::wstring summary();
}
