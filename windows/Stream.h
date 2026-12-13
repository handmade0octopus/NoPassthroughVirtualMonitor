#pragma once
#include <windows.h>

namespace Stream {
enum class Phase { waiting, connected, stopping };
using Progress = void (*)(HWND, Phase);
bool run(HANDLE stop, bool pair, Progress state, HWND window);
}
