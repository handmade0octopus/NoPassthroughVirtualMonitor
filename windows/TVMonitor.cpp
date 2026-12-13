// Build with MSYS2 UCRT64 via Build-Tray.ps1 (includes the resources).
// Driver protocol: https://github.com/nomi-san/parsec-vdd/blob/master/docs/VDD_LIBRARY_USAGE.md
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cfgmgr32.h>
#include <roapi.h>
#include <shellapi.h>
#include <atomic>
#include <string>
#include <thread>
#include <vector>
#include "resource.h"
#include "Preferences.h"
#include "Stats.h"
#include "Stream.h"
#include "Receiver.h"
#include "Firewall.h"

namespace {
constexpr wchar_t title[] = L"NP Virtual Monitor";
constexpr wchar_t windowClass[] = L"NPVMTray";
constexpr wchar_t eventName[] = L"Local\\NPVM.Stop";
constexpr UINT trayMessage = WM_APP + 1, commandMessage = WM_APP + 2, stateMessage = WM_APP + 3;
constexpr DWORD add = 0x22e004, removeDisplay = 0x22a008, ping = 0x22a00c, version = 0x22e010;
enum Command : UINT { startup = 1, toggle, connectTV, disconnectTV, localOnly, pairTV, settings, quit, about,
                      stats, signIn, idleAudio };
enum State : UINT { idle, attaching, connecting, connected, local, pairing, waiting, stopping };

// The UI owns the tray and handles commands even while a session is starting
// or stopping. The worker borrows stop until joined, then reports any error.
State state = idle;
bool quitting = false;
HANDLE stop = nullptr;
std::thread session;
const wchar_t *sessionError = nullptr;
NOTIFYICONDATAW tray{};
HWND aboutWindow = nullptr;

int report(const std::wstring &text, bool error = true) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetFileType(out) == FILE_TYPE_PIPE || GetFileType(out) == FILE_TYPE_DISK) {
        std::string line(text.begin(), text.end());
        line += "\r\n";
        DWORD written;
        WriteFile(out, line.data(), DWORD(line.size()), &written, nullptr);
    } else {
        MessageBoxW(nullptr, text.c_str(), title, MB_OK | (error ? MB_ICONERROR : MB_ICONINFORMATION));
    }
    return error ? 1 : 0;
}

HANDLE openAdapter() {
    GUID id{0x00b41627, 0x04c4, 0x429e, {0xa2,0x6e,0x02,0x65,0xcf,0x50,0xc8,0xfa}};
    ULONG size = 0;
    if (CM_Get_Device_Interface_List_SizeW(&size, &id, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || size < 2)
        return INVALID_HANDLE_VALUE;
    std::vector<wchar_t> paths(size);
    if (CM_Get_Device_Interface_ListW(&id, nullptr, paths.data(), size, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
        return INVALID_HANDLE_VALUE;
    return CreateFileW(paths.data(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

DWORD request(HANDLE adapter, DWORD command, DWORD index = 0) {
    // The driver's remove command takes a big-endian 16-bit slot number.
    BYTE input[32] = {BYTE(index >> 8), BYTE(index)};
    DWORD value = 0, bytes = 0;
    if (!DeviceIoControl(adapter, command, input, sizeof(input), &value, sizeof(value), &bytes, nullptr))
        return MAXDWORD;
    return value;
}

// Only offer a mode change on a standalone, non-primary Parsec screen.
// Never assume the TV will keep a particular \\.\DISPLAY number.
std::wstring virtualScreen() {
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i) {
        if (!(device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DISPLAY_DEVICEW monitor{};
        monitor.cb = sizeof(monitor);
        DWORD count = 0;
        bool found = false;
        for (DWORD j = 0; EnumDisplayDevicesW(device.DeviceName, j, &monitor, 0); ++j) {
            if (!(monitor.StateFlags & DISPLAY_DEVICE_ACTIVE)) continue;
            ++count;
            if (wcsstr(monitor.DeviceID, L"\\PSCCDD0\\")) found = true;
        }
        if (found) {
            if (count != 1 || (device.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) return L"shared";
            return device.DeviceName;
        }
    }
    return {};
}

bool setTVMode(int originalCount) {
    for (int retry = 0; retry < 60 && WaitForSingleObject(stop, 100) == WAIT_TIMEOUT; ++retry) {
        auto name = virtualScreen();
        if (name.empty() || name == L"shared" || GetSystemMetrics(SM_CMONITORS) != originalCount + 1) continue;
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(name.c_str(), ENUM_CURRENT_SETTINGS, &mode)) continue;
        if (mode.dmPelsWidth == 3840 && mode.dmPelsHeight == 2160 && mode.dmDisplayFrequency == 60) return true;
        mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
        mode.dmPelsWidth = 3840;
        mode.dmPelsHeight = 2160;
        mode.dmDisplayFrequency = 60;
        if (ChangeDisplaySettingsExW(name.c_str(), &mode, nullptr, CDS_TEST, nullptr) != DISP_CHANGE_SUCCESSFUL ||
            ChangeDisplaySettingsExW(name.c_str(), &mode, nullptr, 0, nullptr) != DISP_CHANGE_SUCCESSFUL) return false;
    }
    return false;
}

std::wstring installedFile(const wchar_t *name) {
    wchar_t path[MAX_PATH];
    DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    std::wstring file(path);
    file.resize(file.find_last_of(L'\\') + 1);
    return file + name;
}

int showStatus() {
    HANDLE adapter = openAdapter();
    if (adapter == INVALID_HANDLE_VALUE) return report(L"Could not open the Parsec Virtual Display Adapter.");
    DWORD minor = request(adapter, version);
    CloseHandle(adapter);
    if (minor == MAXDWORD) return report(L"Could not query the virtual display driver.");
    auto screen = virtualScreen();
    std::wstring text = L"Parsec VDD: 0." + std::to_wstring(minor) + L"\nActive monitors: " +
                        std::to_wstring(GetSystemMetrics(SM_CMONITORS)) + L"\nVirtual display: " +
                        (screen.empty() ? L"none" : screen);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!screen.empty() && EnumDisplaySettingsW(screen.c_str(), ENUM_CURRENT_SETTINGS, &mode))
        text += L"  " + std::to_wstring(mode.dmPelsWidth) + L"x" + std::to_wstring(mode.dmPelsHeight) +
                L" at " + std::to_wstring(mode.dmDisplayFrequency) + L" Hz";
    HWND window = FindWindowW(windowClass, nullptr);
    DWORD_PTR current = 0;
    const wchar_t *names[] = {L"off", L"starting", L"connecting", L"connected", L"local only", L"pairing",
                              L"connecting", L"disconnecting"};
    if (window && SendMessageTimeoutW(window, commandMessage, 0, 0, SMTO_ABORTIFHUNG, 1500, &current) && current < ARRAYSIZE(names)) {
        text += L"\nTray: running\nTV stream: ";
        text += names[current];
    } else {
        text += window ? L"\nTray: not responding" : L"\nTray: stopped";
    }
    return report(text, false);
}

const wchar_t *runSession(HWND window, Command command) {
    if (!virtualScreen().empty()) return L"A Parsec display is already active. Close that session first.";
    HANDLE adapter = openAdapter();
    if (adapter == INVALID_HANDLE_VALUE) return L"Could not open the Parsec Virtual Display Adapter.";
    int originalCount = GetSystemMetrics(SM_CMONITORS);
    DWORD slot = request(adapter, add);
    if (slot >= 16) {
        CloseHandle(adapter);
        return L"The driver could not add a virtual display.";
    }
    // Keep the display alive even while Windows is changing modes or a menu is open.
    std::atomic_bool attached{true};
    std::thread heartbeat([&] {
        do {
            if (request(adapter, ping) == MAXDWORD) { SetEvent(stop); break; }
            Sleep(70);
        } while (attached);
    });
    bool ready = setTVMode(originalCount);
    bool cancelled = WaitForSingleObject(stop, 0) == WAIT_OBJECT_0;
    bool streamed = true;
    if (ready && !cancelled) {
        PostMessageW(window, stateMessage, command == localOnly ? local : command == pairTV ? pairing : connecting, 0);
        if (command == localOnly) WaitForSingleObject(stop, INFINITE);
        else streamed = Stream::run(stop, command == pairTV, [](HWND w, Stream::Phase phase) {
            auto next = phase == Stream::Phase::waiting ? waiting :
                        phase == Stream::Phase::connected ? connected : stopping;
            PostMessageW(w, stateMessage, next, 0);
        }, window);
    }
    SetEvent(stop);
    attached = false;
    heartbeat.join();
    DWORD removed = request(adapter, removeDisplay, slot);
    CloseHandle(adapter);
    if (removed == MAXDWORD) return L"The virtual display driver did not confirm unplugging.";
    if (!ready && !cancelled) return L"Windows did not extend to a separate 4K 60 Hz display. The virtual display was unplugged.";
    if (!streamed) return L"Check the HDMI input and receiver.\nLog: %LOCALAPPDATA%\\NoPassthroughVirtualMonitor\\session.log";
    return nullptr;
}

// A silver, amber or green monitor is distinguishable on both light and dark taskbars.
HICON monitorIcon(State s) {
    DWORD pixels[16 * 16]{};
    BYTE mask[16 * 2]{};
    auto rect = [&](int x, int y, int w, int h, DWORD color) {
        for (int row = y; row < y + h; ++row)
            for (int col = x; col < x + w; ++col) pixels[(15 - row) * 16 + col] = color;
    };
    DWORD screen = s == idle ? 0xff687587 : (s == connected || s == local) ? 0xff20d783 : 0xffffb534;
    rect(6, 11, 4, 4, 0xff162038);
    rect(3, 13, 10, 3, 0xff162038);
    rect(4, 14, 8, 1, 0xfff1f5ff);
    rect(0, 1, 16, 12, 0xff162038);
    rect(1, 2, 14, 10, 0xfff1f5ff);
    rect(2, 3, 12, 8, screen);
    return CreateIcon(nullptr, 16, 16, 1, 32, mask, reinterpret_cast<BYTE *>(pixels));
}

void refreshTip() {
    if (state != connected) return;
    wcsncpy_s(tray.szTip, Stats::summary().c_str(), _TRUNCATE);
    NOTIFYICONDATAW tip = tray;
    tip.uFlags = NIF_TIP | NIF_SHOWTIP;
    Shell_NotifyIconW(NIM_MODIFY, &tip);
}

void notify(const wchar_t *heading, const wchar_t *message) {
    NOTIFYICONDATAW notice = tray;
    notice.uFlags = NIF_INFO;
    notice.dwInfoFlags = NIIF_WARNING;
    wcscpy_s(notice.szInfoTitle, heading);
    wcscpy_s(notice.szInfo, message);
    Shell_NotifyIconW(NIM_MODIFY, &notice);
}

void updateTray(State next, bool addIcon = false) {
    state = next;
    const wchar_t *labels[] = {L"Disconnected", L"Adding virtual display", L"Starting Sunshine", L"Connected",
                               L"Local display only", L"Pairing", L"Waiting for Moonlight", L"Disconnecting"};
    Stats::stateChanged(labels[state], state == connected);
    if (state == connected) SetTimer(tray.hWnd, 2, 1000, nullptr);
    else KillTimer(tray.hWnd, 2);
    if (state == connected) wcsncpy_s(tray.szTip, Stats::summary().c_str(), _TRUNCATE);
    else swprintf_s(tray.szTip, L"NP Virtual Monitor - %ls. Click for menu", labels[state]);
    HICON old = tray.hIcon;
    tray.hIcon = monitorIcon(state);
    if (Shell_NotifyIconW(addIcon ? NIM_ADD : NIM_MODIFY, &tray)) {
        KillTimer(tray.hWnd, 1);
        if (addIcon) {
            tray.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &tray);
        }
    } else {
        // Explorer can still be starting at sign-in.
        SetTimer(tray.hWnd, 1, 1500, nullptr);
    }
    if (old) DestroyIcon(old);
}

// Modeless: the tray must continue to process stop and ready messages.
INT_PTR CALLBACK aboutProc(HWND window, UINT message, WPARAM wp, LPARAM) {
    static HFONT heading = nullptr;
    if (message == WM_INITDIALOG) {
        HWND label = GetDlgItem(window, IDC_TITLE);
        LOGFONTW font{};
        auto base = reinterpret_cast<HFONT>(SendMessageW(label, WM_GETFONT, 0, 0));
        if (GetObjectW(base, sizeof(font), &font)) {
            font.lfHeight = MulDiv(font.lfHeight, 5, 3);
            font.lfWeight = FW_SEMIBOLD;
            heading = CreateFontIndirectW(&font);
            if (heading) SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(heading), TRUE);
        }
        return TRUE;
    }
    if (message == WM_DESTROY) {
        if (heading) DeleteObject(heading);
        heading = nullptr;
        aboutWindow = nullptr;
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && (LOWORD(wp) == IDCANCEL || LOWORD(wp) == IDOK))) {
        DestroyWindow(window);
        return TRUE;
    }
    if (message == WM_COMMAND && (LOWORD(wp) == IDC_GUIDE || LOWORD(wp) == IDC_LICENSE)) {
        auto file = installedFile(LOWORD(wp) == IDC_GUIDE ? L"SETUP.txt" : L"LICENSE.txt");
        if (file.empty() || reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", file.c_str(),
                                                                   nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            report(L"Could not open the installed document. Run NP Virtual Monitor Setup again.");
        return TRUE;
    }
    return FALSE;
}

void command(HWND window, Command action) {
    if (quitting) return;
    if (action == stats) {
        if (!Stats::show(window)) report(L"Could not open live stats.");
        return;
    }
    if (action == signIn) {
        if (!Preferences::toggleStartup()) report(L"Could not change the NP Virtual Monitor Startup shortcut.");
        return;
    }
    if (action == idleAudio) {
        if (state == idle && !Preferences::toggleAudio())
            report(L"Cannot manage TV audio. Check that AudioEndpoint names one active playback device "
                    "and that it is not a Windows default.");
        return;
    }
    if (action == about) {
        if (!aboutWindow)
            aboutWindow = CreateDialogW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_ABOUT), window, aboutProc);
        if (aboutWindow) {
            ShowWindow(aboutWindow, SW_SHOWNORMAL);
            SetForegroundWindow(aboutWindow);
        } else report(L"Could not open About NP Virtual Monitor.");
        return;
    }
    if (action == settings) {
        ShellExecuteW(nullptr, L"open", L"ms-settings:display", nullptr, nullptr, SW_SHOW);
        return;
    }
    if (action == quit) {
        quitting = true;
        if (state == idle) PostQuitMessage(0);
        else action = disconnectTV;
    }
    if (action == toggle) action = state == idle ? connectTV : disconnectTV;
    if (action == disconnectTV && state != idle && state != stopping) {
        SetEvent(stop);
        updateTray(stopping);
    }
    if (state != idle || (action != connectTV && action != localOnly && action != pairTV)) return;
    stop = CreateEventW(nullptr, TRUE, FALSE, eventName);
    if (!stop || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (stop) CloseHandle(stop);
        stop = nullptr;
        report(L"Another session is still using the virtual monitor. Try again in a moment.");
        return;
    }
    updateTray(attaching);
    session = std::thread([window, action] {
        sessionError = runSession(window, action);
        PostMessageW(window, stateMessage, idle, 0);
    });
}

void showMenu(HWND window) {
    HMENU menu = CreatePopupMenu();
    const wchar_t *label = state == idle ? L"Connect TV" : state == stopping ? L"Disconnecting..." :
                           state == connected || state == local ? L"Disconnect TV" : L"Cancel connection";
    AppendMenuW(menu, state == stopping ? MF_GRAYED : MF_STRING, state == idle ? connectTV : disconnectTV, label);
    SetMenuDefaultItem(menu, 0, TRUE);
    AppendMenuW(menu, MF_STRING, stats, L"Live stats");
    AppendMenuW(menu, MF_STRING, settings, L"Display settings");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    auto launch = Preferences::startup();
    AppendMenuW(menu, launch == Preferences::Startup::on ? MF_CHECKED :
                      launch == Preferences::Startup::off ? MF_UNCHECKED : MF_GRAYED, signIn, L"Start with Windows");
    AppendMenuW(menu, (Preferences::managesAudio() ? MF_CHECKED : MF_UNCHECKED) | (state == idle ? 0 : MF_GRAYED),
                idleAudio, L"Hide TV audio when disconnected");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, about, L"About NP Virtual Monitor");
    AppendMenuW(menu, MF_STRING, quit, L"Exit NP Virtual Monitor");
    POINT p{};
    GetCursorPos(&p);
    SetForegroundWindow(window);
    int item = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, window, nullptr);
    DestroyMenu(menu);
    PostMessageW(window, WM_NULL, 0, 0);
    if (item) command(window, static_cast<Command>(item));
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (message == taskbarCreated || (message == WM_TIMER && wp == 1)) {
        updateTray(state, true);
        return 0;
    }
    if (message == WM_TIMER && wp == 2) {
        Stats::refresh();
        refreshTip();
        return 0;
    }
    if (message == commandMessage) {
        if (wp) command(window, static_cast<Command>(wp));
        return state;
    }
    if (message == stateMessage && session.joinable()) {
        if (wp == idle) {
            session.join();
            CloseHandle(stop);
            stop = nullptr;
            if (quitting) PostQuitMessage(0);
            else {
                bool hidden = Preferences::hideAudio();
                updateTray(idle);
                if (sessionError) notify(L"NP Virtual Monitor disconnected", sessionError);
                else if (!hidden) notify(L"TV audio still visible", L"Check the playback device name and Windows defaults.");
            }
        } else if (state != stopping && wp <= stopping) {
            updateTray(static_cast<State>(wp));
        }
        return 0;
    }
    if (message == WM_CLOSE || (message == WM_ENDSESSION && wp)) {
        command(window, quit);
        return 0;
    }
    if (message == WM_DISPLAYCHANGE && state != idle && state != attaching && state != stopping) {
        auto name = virtualScreen();
        if (name.empty() || name == L"shared") command(window, disconnectTV);
    }
    if (message == trayMessage) {
        UINT action = LOWORD(lp);
        if (action == WM_CONTEXTMENU || action == NIN_KEYSELECT || action == NIN_SELECT || action == WM_LBUTTONUP) {
            // Explorer may send both WM_LBUTTONUP and NIN_SELECT for one click.
            // Compare message times even if the first menu stayed open a while.
            static DWORD lastClick = 0;
            DWORD now = DWORD(GetMessageTime());
            if (action == WM_LBUTTONUP || action == NIN_SELECT) {
                if (lastClick && now - lastClick <= GetDoubleClickTime()) return 0;
                lastClick = now;
            }
            showMenu(window);
        }
        return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}

int runTray(HINSTANCE instance, Command action) {
    // Serialize discovery and window creation when Startup and a shortcut race.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\NPVM.Start");
    if (!mutex || WaitForSingleObject(mutex, 5000) > WAIT_ABANDONED)
        return report(L"Could not start the NP Virtual Monitor tray.");
    HWND window = FindWindowW(windowClass, nullptr);
    if (window || action == disconnectTV || action == quit) {
        if (window && action != startup) PostMessageW(window, commandMessage, action, 0);
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        return 0;
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_MONITOR));
    wc.lpszClassName = windowClass;
    RegisterClassW(&wc);
    window = CreateWindowW(windowClass, title, 0, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    if (!window) return report(L"Could not create the NP Virtual Monitor tray window.");
    bool initialized = SUCCEEDED(RoInitialize(RO_INIT_SINGLETHREADED));
    tray.cbSize = sizeof(tray);
    tray.hWnd = window;
    tray.uID = 1;
    tray.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    tray.uCallbackMessage = trayMessage;
    updateTray(idle, true);
    Preferences::hideAudio();
    command(window, action);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (aboutWindow && IsDialogMessageW(aboutWindow, &msg)) continue;
        if (Stats::window && IsDialogMessageW(Stats::window, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (session.joinable()) {
        SetEvent(stop);
        session.join();
        CloseHandle(stop);
    }
    Preferences::hideAudio();
    Shell_NotifyIconW(NIM_DELETE, &tray);
    DestroyIcon(tray.hIcon);
    DestroyWindow(window);
    if (initialized) RoUninitialize();
    return 0;
}

int setupCommand(HINSTANCE instance, const std::wstring &option) {
    try {
        if (option == L"--enroll") return enrollReceiver(instance) ? report(L"Receiver credential saved.", false) : 1;
        if (option == L"--discover") return report(L"Parsec DisplayId:\n" + Profile::discover(), false);
        if (option == L"--release-audio")
            return !Preferences::managesAudio() || Preferences::toggleAudio() ? 0 : 1;
        auto settings = Profile::load();
        if (option == L"--check") {
            Receiver receiver(settings);
            receiver.authenticate();
            receiver.check();
            return report(L"Authenticated. Receiver control is ready.", false);
        }
        Firewall::update(settings, option == L"--remove-firewall");
        return report(L"Firewall rules updated.", false);
    } catch (const Profile::Error &e) {
        std::string message = e.message;
        return report(std::wstring(message.begin(), message.end()));
    }
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int) {
    std::wstring option(args);
    option.erase(option.find_last_not_of(L" \t") + 1);
    if (option == L"--enroll" || option == L"--check" || option == L"--discover" ||
        option == L"--firewall" || option == L"--remove-firewall" || option == L"--release-audio") {
        if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return report(L"Cannot initialize Windows APIs.");
        int result = setupCommand(instance, option);
        RoUninitialize();
        return result;
    }
    if (option == L"--status") return showStatus();
    if (option == L"--about") return runTray(instance, about);
    if (option == L"--stats") return runTray(instance, stats);
    if (option == L"--tray") return runTray(instance, startup);
    if (option.empty()) return runTray(instance, toggle);
    if (option == L"--on") return runTray(instance, connectTV);
    if (option == L"--off") return runTray(instance, disconnectTV);
    if (option == L"--local") return runTray(instance, localOnly);
    if (option == L"--pair") return runTray(instance, pairTV);
    if (option == L"--exit") return runTray(instance, quit);
    return report(L"Run again to toggle, or use --tray, --on, --off, --local, --status, --stats, --about or --exit.\n"
                  L"Setup: --discover, --firewall, --remove-firewall, --enroll, --check, --pair.");
}
