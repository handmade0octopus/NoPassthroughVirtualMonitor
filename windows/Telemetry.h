#pragma once
#include <windows.h>
#include <atomic>
#include <string>

namespace Stats {
struct Counters {
    std::atomic_ulong frames{0};
    std::atomic_int rttUs{-1};
};
void sample(HANDLE stop, HANDLE process, const std::wstring &peer, const Counters &counters, bool audio);
}
