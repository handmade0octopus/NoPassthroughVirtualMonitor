// Private Sunshine host and NPVM/1 lease. Only the driver thread owns the
// Parsec slot, and it keeps running until both sides have finished cleanup.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "Stream.h"
#include "Receiver.h"
#include "Preferences.h"
#include "Telemetry.h"
#include <roapi.h>
#include <bcrypt.h>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <thread>
#include <vector>

using Profile::require;
namespace {
struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    ~Handle() { close(); }
    void close() {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = nullptr;
    }
};

struct Log {
    ULONGLONG start = GetTickCount64();
    FILE *file = _wfopen(Profile::path(L"session.log").c_str(), L"w");
    ~Log() { if (file) fclose(file); }
    void write(const std::string &line) {
        if (!file) return;
        fprintf(file, "[%llu ms] %s\n", GetTickCount64() - start, line.c_str());
        fflush(file);
    }
};

// A private pipe gives us the current process's output, including frame
// sequence numbers. Don't save verbose diagnostics, PINs or input to disk.
struct Output {
    Handle pipe, changed;
    std::thread reader;
    std::string startup;
    std::string expectedSink;
    Stats::Counters counters;
    std::atomic_bool ready{false}, connected{false}, failed{false}, closing{false};
    std::atomic_bool sinkConfirmed{false}, stereo{false};
    unsigned long long lastFrame = ~0ULL;

    void line(const std::string &text) {
        if (!ready) {
            if (startup.size() + text.size() > 4 * 1024 * 1024) { failed = true; return; }
            startup += text;
            startup += '\n';
            if (text.find("Configuration UI available") != std::string::npos) {
                ready = true;
                SetEvent(changed.value);
            }
        } else if (text.find("CLIENT DISCONNECTED") != std::string::npos) {
            failed = true;
        } else if (text.find("CLIENT CONNECTED") != std::string::npos) {
            connected = true;
            SetEvent(changed.value);
        } else if (text.find("Capturing audio from sink") != std::string::npos) {
            if (expectedSink.empty() || text.find(expectedSink) == std::string::npos) failed = true;
            else sinkConfirmed = true;
        } else if (text.find("48 kHz") != std::string::npos && text.find("2 channels") != std::string::npos) {
            stereo = true;
        } else if (connected) {
            // One line per FEC block, possibly several blocks per frame.
            constexpr char marker[] = "Sent Frame seq [";
            auto pos = text.find(marker);
            if (pos == std::string::npos) return;
            unsigned long long seq;
            auto end = text.data() + text.size();
            auto parsed = std::from_chars(text.data() + pos + sizeof(marker) - 1, end, seq);
            if (parsed.ec == std::errc{} && parsed.ptr < end && *parsed.ptr == ']' && seq != lastFrame) {
                lastFrame = seq;
                ++counters.frames;
            }
        }
    }

    void read() {
        char buffer[32768];
        DWORD n;
        std::string partial;
        while (!closing && ReadFile(pipe.value, buffer, sizeof(buffer), &n, nullptr) && n) {
            const char *start = buffer, *end = buffer + n;
            while (start < end && !failed) {
                auto newline = static_cast<const char *>(memchr(start, '\n', end - start));
                partial.append(start, newline ? newline : end);
                if (partial.size() > 1024 * 1024) { failed = true; break; }
                if (!newline) break;
                line(partial);
                partial.clear();
                start = newline + 1;
            }
            if (failed) SetEvent(changed.value);
        }
        failed = true;
        SetEvent(changed.value);
    }
    void join() {
        if (!reader.joinable()) return;
        closing = true;
        CancelIoEx(pipe.value, nullptr);
        reader.join();
    }
};

// Only the child and this GUI process may be attached to its private console.
bool interrupt(DWORD pid) {
    if (!AttachConsole(pid)) return false;
    DWORD ids[2];
    bool ok = GetConsoleProcessList(ids, 2) == 2 && (ids[0] == pid || ids[1] == pid) &&
              SetConsoleCtrlHandler(nullptr, TRUE) && GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
    if (ok) Sleep(120);
    FreeConsole();
    return ok;
}

struct Host {
    Log &log;
    Handle job, process, input;
    Output output;
    explicit Host(Log &logger) : log(logger) {}
    ~Host() {
        if (process.value && WaitForSingleObject(process.value, 0) == WAIT_TIMEOUT) {
            if (!interrupt(GetProcessId(process.value))) log.write("Private console interrupt failed.");
            if (WaitForSingleObject(process.value, 3000) != WAIT_OBJECT_0)
                log.write("Host shutdown timed out; closing private job.");
        }
        job.close();
        if (process.value) WaitForSingleObject(process.value, 1000);
        output.join();
    }

    void launch(const std::wstring &dir, const std::wstring &args, const std::string &pin) {
        Handle childIn, childOut, childError, thread;
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        output.changed.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        childError.value = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       &inherit, OPEN_EXISTING, 0, nullptr);
        require(output.changed.value && childError.value != INVALID_HANDLE_VALUE &&
                CreatePipe(&childIn.value, &input.value, &inherit, 0) &&
                CreatePipe(&output.pipe.value, &childOut.value, &inherit, 262144) &&
                SetHandleInformation(input.value, HANDLE_FLAG_INHERIT, 0) &&
                SetHandleInformation(output.pipe.value, HANDLE_FLAG_INHERIT, 0), "Could not create private host pipes.");
        job.value = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        require(job.value && SetInformationJobObject(job.value, JobObjectExtendedLimitInformation,
                                                     &limits, sizeof(limits)), "Could not create private host job.");
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = childIn.value;
        si.StartupInfo.hStdOutput = childOut.value;
        si.StartupInfo.hStdError = childError.value;
        SIZE_T bytes = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<BYTE> storage(bytes);
        si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        require(InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &bytes), "Could not isolate host handles.");
        HANDLE handles[]{childIn.value, childOut.value, childError.value};
        PROCESS_INFORMATION pi{};
        auto exe = dir + L"\\sunshine.exe";
        auto command = L"\"" + exe + L"\" " + args;
        // A hidden launcher may have passed down "ignore Ctrl+C".
        SetConsoleCtrlHandler(nullptr, FALSE);
        bool started = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                handles, sizeof(handles), nullptr, nullptr) &&
            CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                           EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
                           nullptr, dir.c_str(), &si.StartupInfo, &pi);
        DeleteProcThreadAttributeList(si.lpAttributeList);
        require(started, "Cannot launch Sunshine. Check HostDirectory.");
        process.value = pi.hProcess;
        thread.value = pi.hThread;
        if (!AssignProcessToJobObject(job.value, process.value) || ResumeThread(thread.value) == MAXDWORD) {
            TerminateProcess(process.value, 1);
            throw Profile::Error{"Could not isolate Sunshine."};
        }
        output.reader = std::thread(&Output::read, &output);
        if (!pin.empty()) {
            DWORD n;
            auto line = pin + "\n";
            require(WriteFile(input.value, line.data(), DWORD(line.size()), &n, nullptr) && n == line.size(),
                    "Could not supply pairing PIN.");
        }
    }

    void wait(HANDLE stop, DWORD ms) {
        HANDLE events[]{stop, process.value, output.changed.value};
        auto result = WaitForMultipleObjects(ARRAYSIZE(events), events, FALSE, ms);
        require(result != WAIT_OBJECT_0, "Cancelled.");
        require(result == WAIT_TIMEOUT || result == WAIT_OBJECT_0 + 2, "Sunshine exited unexpectedly.");
        require(!output.failed, "Moonlight disconnected or host output ended.");
    }
};

void watch(Host &host, Receiver &receiver, HANDLE stop, const std::wstring &peer, bool audio,
           Stream::Progress state, HWND window) {
    auto &out = host.output;
    auto deadline = GetTickCount64() + 40000;
    ULONGLONG next = 0;
    bool connected = false;
    bool audioConfirmed = false;
    std::thread sampler;
    try {
        for (;;) {
            auto now = GetTickCount64();
            if (!connected && out.connected) {
                connected = true;
                host.log.write("Receiver connected.");
                state(window, Stream::Phase::connected);
                sampler = std::thread(Stats::sample, stop, host.process.value, peer, std::cref(out.counters), audio);
            }
            require(connected || now < deadline, "Moonlight did not connect in time.");
            if (!audioConfirmed && audio && out.sinkConfirmed && out.stereo) {
                host.log.write("Dedicated playback confirmed: 48 kHz stereo.");
                audioConfirmed = true;
            }
            if (now >= next) {
                out.counters.rttUs = receiver.keep();
                next = GetTickCount64() + 2000;
            }
            now = GetTickCount64();
            host.wait(stop, now >= next ? 0 : DWORD(next - now));
        }
    } catch (...) {
        bool cancelled = WaitForSingleObject(stop, 0) == WAIT_OBJECT_0;
        SetEvent(stop);
        state(window, Stream::Phase::stopping);
        if (!receiver.close()) host.log.write("Receiver closed before stop acknowledgement.");
        if (sampler.joinable()) sampler.join();
        if (!cancelled) throw;
    }
}

void connectHost(Log &log, HANDLE stop, bool pair, Stream::Progress state, HWND window) {
    auto settings = Profile::load();
    Host host(log);
    Receiver receiver(settings, stop); // dies before Host on every error path
    auto source = receiver.source();
    auto id = Profile::displayId(settings);
    auto audio = pair ? std::wstring{} : Preferences::playbackId(settings.audio);
    auto args = L"bind_address=" + source + L" output_name=" + id +
                L" \"sunshine_name=NP Virtual Monitor\" min_log_level=0 log_path=NUL";
    if (audio.empty()) {
        args += L" stream_audio=disabled";
        if (!pair) log.write("Dedicated playback unavailable; video only.");
    } else {
        args += L" stream_audio=enabled audio_sink=" + audio + L" virtual_sink=" + audio;
    }
    std::string pin;
    if (pair) {
        ULONG random;
        require(BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&random), sizeof(random),
                                BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0, "Cannot create pairing PIN.");
        pin = std::to_string(1000 + random % 9000);
        args = L"-0 " + args;
    }
    if (WaitForSingleObject(stop, 0) == WAIT_OBJECT_0) return;
    log.write("Starting Sunshine.");
    host.output.expectedSink.assign(audio.begin(), audio.end());
    host.launch(settings.directory, args, pin);
    host.wait(stop, 45000);
    require(host.output.ready, "Sunshine startup timed out.");
    auto offset = Profile::verifyCapture(host.output.startup, id, audio);
    std::string{}.swap(host.output.startup);
    log.write("Verified HEVC NVENC capture: 3840x2160 ParsecVDA at " + offset);
    receiver.authenticate();
    host.wait(stop, 0);
    if (pair) {
        receiver.pair(pin);
        log.write("Moonlight paired and app list verified.");
        return;
    }
    // No device activation for local-only, pairing, host startup, capture
    // failures, unreachable peers or a mismatched certificate.
    if (!audio.empty()) {
        log.write("Preparing dedicated playback.");
        require(Preferences::routeAudio(GetProcessId(host.process.value), audio, settings.audio, stop),
                "Could not verify the dedicated playback route.");
    }
    host.wait(stop, 0);
    require(!host.output.connected, "Unexpected client before OPEN.");
    log.write("Opening receiver.");
    receiver.open();
    state(window, Stream::Phase::waiting);
    log.write("Receiver started.");
    watch(host, receiver, stop, settings.address, !audio.empty(), state, window);
}
}

bool Stream::run(HANDLE stop, bool pair, Progress state, HWND window) {
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return false;
    bool ok = false;
    try {
        Log log;
        try {
            connectHost(log, stop, pair, state, window);
            ok = true;
        } catch (const Profile::Error &e) {
            log.write(e.message);
            ok = std::string(e.message) == "Cancelled.";
        } catch (...) {
            log.write("Could not run the media session.");
        }
        log.write("Stream closed.");
    } catch (...) {}
    RoUninitialize();
    return ok;
}
