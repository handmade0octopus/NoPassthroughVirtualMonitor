#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <psapi.h>
#include <cmath>
#include "Telemetry.h"
#include "Stats.h"

namespace {
// nvmlEncoderSessionInfo_t. The driver's FPS is not the number of frames
// delivered to the network. Use only latency from the matching HEVC session.
struct Encoder {
    unsigned session, pid, vgpu, codec, width, height, fps, latencyUs;
};
struct Nvml {
    HMODULE dll = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template<class T> T symbol(const char *name) {
        auto fn = dll ? GetProcAddress(dll, name) : nullptr;
        static_assert(sizeof(T) == sizeof(fn));
        T result;
        memcpy(&result, &fn, sizeof(result));
        return result;
    }
    using Action = int (*)();
    Action init = symbol<Action>("nvmlInit_v2"), shutdown = symbol<Action>("nvmlShutdown");
    int (*count)(unsigned *) = symbol<decltype(count)>("nvmlDeviceGetCount_v2");
    int (*device)(unsigned, void **) = symbol<decltype(device)>("nvmlDeviceGetHandleByIndex_v2");
    int (*sessions)(void *, unsigned *, Encoder *) = symbol<decltype(sessions)>("nvmlDeviceGetEncoderSessions");
    bool loaded = init && shutdown && count && device && sessions && init() == 0;
    ~Nvml() {
        if (loaded) shutdown();
        if (dll) FreeLibrary(dll);
    }
    int latency(DWORD pid) {
        unsigned devices = 0;
        if (!loaded || count(&devices)) return -1;
        int result = -1;
        for (unsigned i = 0; i < devices; ++i) {
            void *gpu;
            Encoder entries[64];
            unsigned n = ARRAYSIZE(entries);
            if (device(i, &gpu) || sessions(gpu, &n, entries) || n > ARRAYSIZE(entries)) continue;
            for (unsigned j = 0; j < n; ++j) {
                auto &e = entries[j];
                if (e.pid != pid || e.codec != 1 || e.width != 3840 || e.height != 2160) continue;
                if (result >= 0) return -1;
                result = int(e.latencyUs);
            }
        }
        return result;
    }
};

ULONGLONG processTime(HANDLE host) {
    FILETIME created, ended, kernel, user;
    if (!GetProcessTimes(host, &created, &ended, &kernel, &user)) return 0;
    auto ticks = [](const FILETIME &t) { return (ULONGLONG(t.dwHighDateTime) << 32) + t.dwLowDateTime; };
    return ticks(kernel) + ticks(user);
}
}

// Neither a stalled GPU driver nor a busy UI should block a lease heartbeat.
void Stats::sample(HANDLE stop, HANDLE process, const std::wstring &peer, const Counters &counters, bool audio) {
    IN_ADDR address{};
    MIB_IF_ROW2 nic{};
    if (!InetPtonW(AF_INET, peer.c_str(), &address) ||
        GetBestInterface(address.s_addr, &nic.InterfaceIndex) != NO_ERROR) nic.InterfaceIndex = 0;
    auto bytesSent = [&]() -> ULONGLONG {
        return nic.InterfaceIndex && GetIfEntry2(&nic) == NO_ERROR ? nic.OutOctets : 0;
    };
    auto pid = GetProcessId(process);
    auto cores = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    Nvml nvml;
    auto last = GetTickCount64(), cpu = processTime(process), bytes = bytesSent();
    auto frames = counters.frames.load();
    while (WaitForSingleObject(stop, 1000) == WAIT_TIMEOUT) {
        auto now = GetTickCount64(), current = processTime(process), sent = bytesSent();
        auto count = counters.frames.load();
        double ms = double(now - last);
        if (ms <= 0) continue;
        Sample point;
        if (count) point.fps = int(std::round((count - frames) * 1000.0 / ms));
        point.rttUs = counters.rttUs.load();
        if (cpu && current >= cpu && cores)
            point.cpuTenths = int(std::round((current - cpu) / (10.0 * ms * cores)));
        if (bytes && sent >= bytes) point.uploadKbps = int(std::round((sent - bytes) * 8.0 / ms));
        PROCESS_MEMORY_COUNTERS mem{};
        if (GetProcessMemoryInfo(process, &mem, sizeof(mem))) point.ramMiB = int(mem.WorkingSetSize >> 20);
        point.audio = audio;
        point.encodeUs = nvml.latency(pid);
        if (GetTickCount64() - now < 3000) publish(point);
        last = now;
        cpu = current;
        bytes = sent;
        frames = count;
    }
}
